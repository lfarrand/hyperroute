# Placemate source checks, 2026-12-21

## Scope and clean-room method

We checked [Placemate](https://placemate.io/) against `main` at `023167d1` and plan items 1 to 198.
Parallel CLI used the `ultra` processor for run `trun_a9856c0370424028898cd887e67784bb`.
[PROMPT.txt](PROMPT.txt) contains the exact request. [REPORT.md](REPORT.md) contains the reply as received.
The prompt names neither this project nor its author.

We read the product, demo and license pages in the [site map](https://placemate.io/sitemap.xml).
We checked the HTTP headers of the two demo files. We read the separate public Cynthion design at its release tag.
We did not install Placemate, start a trial, open an account, submit a board or inspect the viewer code.
No vendor code, board, model or asset enters the repository.

## Product, distribution and terms

- The [imprint](https://placemate.io/imprint/) identifies Fermium GmbH in Switzerland and [Patrick Walther](https://fermium.ch/en/) as founder.
  It does not identify each developer. The [changelog](https://placemate.io/changelog/) starts with Altium support in `0.1.0` on October 21, 2026.
  Version `0.8.0` added KiCad on November 10. Version `1.0.0` added Windows code signatures on December 8.

- The [KiCad plugin](https://placemate.io/kicad/) uses the editor API on Windows, macOS and Linux with KiCad 10.0 or later.
  It reads unsaved changes, fields, variant data, pad and pin names, footprint types and STEP models.
  The [Altium extension](https://placemate.io/altium/) supports Designer 26 and Develop on Windows.
  It reads embedded models from a saved board and can use an alternate part in a variant.

- The [manual](https://placemate.io/docs/#cli) describes a Windows CLI and a board JSON export.
  It shows `placemate check` with `--pnp` and `--models`. It gives no list of errors or coordinate tolerances for these checks.
  The manual lists no CLI in the macOS or Linux packages.
  One offline HTML file contains a 2D view, a WebGL 2 view and a bill of materials (BOM).

- The [price](https://placemate.io/pricing/) is USD 25 per person once for both editors and future versions.
  The [terms of November 10](https://placemate.io/terms/) permit distribution of the generated HTML without a seat for each reader.
  Fermium retains the proprietary software rights. The terms prohibit copies, changes, redistribution and `reverse engineering` except where the law permits them.

- Fermium states that the full product and output files make no network requests.
  The [privacy policy of November 22](https://placemate.io/privacy/) covers the website and the trial separately.
  The browser keeps demo progress locally. The 30-day trial requests a key once or uses email.
  The server keeps device and IP hashes, dates and version data while Fermium offers the trial.
  It keeps order records for ten years.

  We did not measure network activity.

## What the guide does

The [manual](https://placemate.io/docs/#phases) describes a sequence for a person who fits parts on a finished layout.
It separates the two surface-mount sides from through-hole work.
An explicit phase takes priority over mount data. A plated lead hole can decide the class when the fields do not.
The manual excludes thermal vias from that rule.

The [product page](https://placemate.io/#features) describes the nearest part in a BOM row and a view of resistors below light pipes.
The viewer can turn the camera or make an obstruction transparent.
The [guide](https://placemate.io/docs/#progress) tracks 1 to 20 boards, skipped parts, undo and local state export.
The manual describes a change display after a new export. It gives no identity or conflict algorithm.

The [polarity rules](https://placemate.io/docs/#polarity) use pad names and then schematic pin names.
A pin-1 mark gives orientation. A pad number alone cannot identify a cathode.
The manual gives no rule for contradictory evidence. We propose a test for this case in item 197.

We found no documented CAD placement optimizer, floorplan editor, schematic generator, data-sheet extractor or router.
We found no evidence of a Cadence interface, DXF constraint import, model service or hosted layout solver.
The site map lists no separate blog or public developer API. The CLI examples describe local files.

The [InteractiveHtmlBom issue tracker](https://github.com/openscopeproject/InteractiveHtmlBom/issues) belongs to another product.
[Issue 551](https://github.com/openscopeproject/InteractiveHtmlBom/issues/551) describes an explicit false override for do not populate (DNP).
This is a test case for item 199. We found no evidence of this defect in Placemate.

## Public demos and independent checks

The [demo page](https://placemate.io/demo/) links the Altium and KiCad files.
Both files returned HTTP 200 on December 21. The server gave December 8, 2026 as the last change date.
The [home page](https://placemate.io/) supplies the counts below. They measure demo content only.

| Demo | Parts | BOM lines | Models | HTTP content length in bytes |
|---|---:|---:|---:|---:|
| [EuroC](https://placemate.io/demo/euroc.placemate.html) | 104 | 36 | 23 | 596,500 |
| [Cynthion](https://placemate.io/demo/cynthion.placemate.html) | 348 | 63 | 27 | 1,214,288 |

We found no public EuroC board source or independent assembly error rate in these materials.
We did not verify model counts, BOM groups, operator time or Placemate output.
The demos give no route, DRC or thermal result for a comparison.

### Cynthion r1.4.0

Great Scott Gadgets supplies the [board](https://github.com/greatscottgadgets/cynthion-hardware/blob/13aa71c2fb0be3837cd2ec580ee5d2c25fc1c678/cynthion.kicad_pcb) under [CERN-OHL-P-2.0](https://github.com/greatscottgadgets/cynthion-hardware/blob/13aa71c2fb0be3837cd2ec580ee5d2c25fc1c678/LICENSE).
Tag `r1.4.0` resolves to `13aa71c2fb0be3837cd2ec580ee5d2c25fc1c678`.
We counted top-level footprints, their copper side and their `attr` flags in board blob `1ec4ecee88c9ac517b502a53c0fdc7a83ddd7149`.
The file declares format `20221018`. We exported a position CSV with KiCad 10.0.9 on a temporary copy.

| Selection | Top | Bottom | Total |
|---|---:|---:|---:|
| All footprints | 95 | 253 | 348 |
| Without `exclude_from_bom` | 87 | 208 | 295 |
| Without `exclude_from_pos_files` | 85 | 197 | 282 |
| KiCad position CSV | 85 | 197 | 282 |

The page gives 348 parts and 208 on the bottom. These figures match different rows.
We cannot establish that the demo uses the exact release file or the same filters.

The 53 footprints that exclude BOM output also exclude position output.
Another 13 exclude position output alone. For example, `J6` and `U15` have this flag.
The flags alone do not establish which parts a person must fit.

### KiCad 10.0.9 controls

The [KiCad 10 manual](https://docs.kicad.org/10.0/en/eeschema/eeschema.html#schematic-design-variants) describes independent DNP, BOM and position flags.
Overrides apply per symbol instance. A sheet can also exclude its parts from assembly.
The [file format](https://dev-docs.kicad.org/en/file-formats/sexpr-intro/) distinguishes a pad number from its schematic pin name.

We checked the [KiCad CLI manual](https://docs.kicad.org/10.0/en/cli/cli.html) and the installed command help.
We used copies of two installed demos on Windows.
We used a separate output file for each command.

```text
kicad-cli pcb export pos --format csv --units mm -o positions.csv BOARD.kicad_pcb
kicad-cli sch export bom -o parts.csv BOARD.kicad_sch
```

- **RoyalBlue54L-Feather.** The BOM had 59 rows. The position file had 50.
  With `--exclude-dnp` on both commands, each file had the same 48 references.
  The BOM lost 11 test points. The position file lost `R2` and `R3`.

  These resistors have `exclude_from_bom dnp`.
  Test point `TP1` has `exclude_from_pos_files dnp`.

  KiCad reported a font substitution from Ubuntu Sans to Verdana Bold for the position exports.
  We compared fields and references only. This demo is separate from the 29-board benchmark.

- **StickHub.** The position file had 35 top and 51 bottom rows.
  With `--bottom-negate-x`, all 51 bottom X signs changed. References, packages, values, Y coordinates, angles and sides were identical.
  For `C1`, X changed from `156.022970` to `-156.022970` mm. Y stayed at `-94.994796` mm and the angle stayed at 45 degrees.

These checks concern KiCad export options only. We did not run a router, a benchmark or a DRC comparison.

## Comparison with items 1 to 198

We checked the [plan](../../PLAN.md), the [architecture](../../ARCHITECTURE.md) and the source at `023167d1`.
We selected priorities 1 and 2 from the report. Item 201 limits priority 4 to a vertical tool. All three new checks use local data and deterministic C++20.
The costs are estimates. Each experiment can reject a proposal before a full implementation.

| Report rank | Proposal and cost | Evidence and current code | Smallest useful test and rejection criterion |
|---|---|---|---|
| 1 | **199. Variant parts list and BOM check** (medium) | Cynthion and RoyalBlue show separate export filters. `operating_power` (163) reads DNP. `altium_reader` (165) reads project variants. `placement_reuse` (101) transfers positions. None checks the KiCad BOM against the selected population. | Use one part with a base DNP flag and an explicit false override. Reject the resolver if it loses the part or treats a missing override as false. |
| 2 | **200. Position file check** (medium) | The manual mentions `--pnp`. StickHub shows the effect of a sign convention. `placement_io` (42) gives the anchor, angle and side. Items 107, 147, 186 and 198 check pads, copper, board identity or schematic parity. | Export one asymmetric bottom part twice. Reject a check that accepts both X signs under one fixed profile or rejects a correctly declared reflection. |
| 4 | **201. Tool access by assembly order** (large) | The light pipe gives a visibility example. The physical check is our proposal. `assembly_placement_audit` (124) checks heat and screw access. `PlacementPart::body_world` gives an outline without a height guarantee. | Put a tall body next to a short part. Reject the model if both orders give the same answer when only one blocks a vertical tool. |

The primary risks are a wrong variant, an undeclared coordinate frame and unknown body dimensions.
An absent fact must prevent a positive result for that check. No check needs a Placemate decoder, mesh or model license.
The first two checks help teams that send assembly files to a manufacturer.
The third helps with dense boards and known tool dimensions. It cannot prove access for an arbitrary hand motion.

### Why we defer the assembly journal (report rank 3)

The journal in report section 10 needs an operator log and an identity for each physical board. A design file cannot supply either fact.
If a future product needs this function, first replay an undo across two boards and change one alternate part.
Reject any replay that transfers a completion to the wrong board or keeps it after the part changes.
Item 199 records the source identity so that a later comparison can detect stale data.

### Overlap and exclusions

| Suggestion | Decision |
|---|---|
| Pin identity, polarity and ambiguous names | Add evidence and contradictory LED cases to open item 197. `kicad_pcb` already reads `pinfunction`. Reuse the object links in item 170. |
| Interactive review, search, state export and undo | Items 62, 63, 85, 92, 170 and 171 cover board review and editor changes. Defer fuzzy search, a foot pedal, a multi-board guide and phase preferences. They require an operator interface. |
| Active variant versus a route experiment | Item 121 proposes to remove optional terminals from a hypothetical route. Item 199 preserves every pad. Neither BOM exclusion nor position exclusion establishes DNP. |
| Placement, fixed parts, groups and score | `placer`, `region_infer`, `copperhead_parity`, `floorplan_svg` and `place_route_loop` cover items 46–49, 61, 96, 101–103, 115, 125, 175 and 178. The guide orders assembly operations after layout. |
| Alternate parts and circuit ratings | Items 43–45, 100, 157, 163–168 and 176–177 cover part data, current, import and power. Keep resolved part identity in 199. Do not infer electrical equivalence from a BOM value. |
| Thermal, power, bus and repeated channels | Items 48–49, 69–70, 126, 150–156, 169, 179 and 192–196 cover these topics. `thermal_placement` scores heat. Item 195 proposes `channel_arrays`. A sequence for manual assembly adds no evidence for a new CAD algorithm. |
| Benchmark adapter or corpus | Items 105, 111 and 184 concern board fixtures or layout engines. The guide produces no routed board. Keep the Cynthion counts as evidence only. |
| Model conversion, camera controls and a second viewer | Missing STEP models can hide a part. A transparent body can still obstruct a tool. Item 201 uses explicit dimensions. Omit STEP conversion, proprietary formats, viewer code and cloud services. |
