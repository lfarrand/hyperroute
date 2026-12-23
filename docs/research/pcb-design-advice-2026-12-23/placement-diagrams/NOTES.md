# Placement diagrams: notes, 2026-12-23

**Page:** [Are you making placement diagrams?](https://cushychicken.github.io/placement-diagrams/), Nash Reilly, dated 10-03-2021 on the page.
**HyperRoute:** commit `31745b34`. All `file:line` references use this commit.
**Research:** run `trun_a9856c037042402892a6cae6b2c87aa6` ([REPORT.md](REPORT.md)) and one follow-up run `trun_a9856c03704240289ae6adaf76d42999` ([REPORT-followup.md](REPORT-followup.md)).

**Local checks.** The scripts are in `work/`. They wrote only in a temporary folder and in this folder.
They used an existing binary of the same commit with `--place-only`. This mode places parts but does not route. There was no build and no routing run.

## Main result

HyperRoute already has most of the content of a placement diagram: blocks, regions, connector edges, keep-away distances and block adjacency.
Three parts are missing:

1. **The check.** The placer ignores some floorplan rules and gives no message.
2. **The exchange.** The placer does not use a KiCad placement rule area. HyperRoute cannot write its inferred blocks as a floorplan file.
3. **The pin groups.** The picture shows no pins and no buses. No report gives the side of a chip where a bus leaves.

The page gives no numeric limit for a board. We found no measurement that shows the benefit of the diagram itself.

## 1. Advice list

| # | Advice on the page | HyperRoute today | Result |
|---|---|---|---|
| 1 | Make a placement diagram early, before the layout. The author needs about one hour for a simple board of 2 or 4 layers, and about one day for a larger board. | `--floorplan FILE` reads a JSON floorplan (`src/placer.cpp:2302`). `--floorplan-svg` draws the regions at the input positions (`src/floorplan_svg.cpp:81`). Items 46, 47 and 175. | covered for input. **gap** for output: no function writes a floorplan file, except for channel arrays (`src/placement_io.cpp:2126`). |
| 2 | Use one block for each chip. | `region_infer` makes blocks from the floorplan, KiCad groups, sheets or the netlist. Items 47 and 301. | covered |
| 3 | Use sub-blocks for the pin groups of each chip, at the place where the package puts them. | The wirelength uses the real pin positions and tries quarter turns (`src/placer.cpp:1173`, `4236`). There is no pin-group object, report or picture. | **gap** |
| 4 | Draw lines between pin groups for buses and IO connections. | `bus_airline_crossings` counts crossings for each bus (`src/placer.cpp:5165`, item 125). The SVG has no lines between blocks. | **gap** for the picture, covered for the count |
| 5 | Show the connections that use a meaningful area of the board. | Inferred adjacency uses the shared signal nets and leaves out nets that touch more than six regions (`src/region_infer.cpp:3193`). No report gives the width that a bus needs. | **gap**, small. See item D below. |
| 6 | Make a more detailed diagram for a chip with many pins, and plan its breakout. | Items 55, 70, 131 and 245 cover escape lanes, bus order and corridors in the router. | covered or planned (item 245) |
| 7 | Use the diagram to plan connector locations. | `connectors` and `part_rules` give an edge, an angle and a margin. Items 103 and 305. | covered, planned (item 305) for curved edges |
| 8 | Use the diagram to discuss the design with mechanical, RF and industrial designers. | The SVG shows the outline, fences, sides, holes and a legend (item 175). | covered in part. Items C and D add an editable file and the buses. |
| 9 | Give the plan to the PCB designer to leave time for skew and pair matching. | A user can give the JSON file to the placer. A KiCad user cannot give the same plan with KiCad rule areas. | **gap** for the KiCad path |
| 10 | Close the gap between the schematic and the layout: a schematic shows logic, a layout must obey the package pins. | `region_infer` reads the sheets and the netlist. Item 301 improves agreement from 74.2% to a target of 90%. | planned (item 301) |
| 11 | The vendor often gives only a reference design. System integration is the task of the designer. | Item 115 can change cited data-sheet rules into floorplan rules. | not applicable as a check |

### Related intent that the page does not name

| Intent | HyperRoute today | Result |
|---|---|---|
| Order of signal flow | `audit_placement_intent` counts reversals and the detour (`src/board_audit.cpp:5637`, item 102). Only C++ code can request it. No command option exists. | **gap** in the command line. See item A. |
| Current loops | Item 102 checks the loop area through the same C++ option. `region_infer` finds commutation loops. | covered, with the same limit |
| Keep-out for parts | Rule areas that forbid footprints go to the placer (`src/place_route_loop.cpp:938`). | covered |
| Region for a set of parts, in KiCad | The reader keeps only `sheetname` (`src/placement_io.cpp:1533`). No placement code uses it. | **gap**. See item B. |
| Rules for one part: edge, fixed point, distance to a pin | Item 302 will add forces. The final check covers only rules that touch an edge connector (`src/placer.cpp:975`, `986`). | planned (item 302) for the forces, **gap** for the check |

## 2. Source check

### Checks on HyperRoute

| Check | Result |
|---|---|
| **An impossible part rule.** C1 must be within 0.01 mm of pin 1 of U1. | **Ignored with no message.** With `--place missing` on the USB-C test board, the command returns exit code 0 and `ok: true`. With `--place all`, the output board has the same hash as without the rule. |
| **The same rule on the edge connector J1,** which already has its position. | **Also ignored.** The code makes connector rules only for parts that can move (`src/placer.cpp:905-912`). Thus the command checks no part rule on a finished board. |
| **A KiCad placement rule area** for a group of R1, R2 and C1. | **Ignored.** All positions are equal with and without the area. No part of the group is in the area. The report does not name the area. |
| **A block that uses `ref_globs`.** | **Each part is in two blocks.** With `C*`, the inferred digital block keeps 13 parts. With the same eight references in `refs`, it has 8. The region hint copies only `refs` (`src/place_route_loop.cpp:325`). The user guide asks for explicit references, but no message appears. |
| **How often tracked boards have an active placement rule area.** | **1 board of 88** (the Jetson board). It has two active areas, both by component class (`DCDC_SOM` and `DCDC_20V`). HyperRoute does not read this source type. |

On the USB-C board, `--place all` could not place J2 and returned exit code 3, with and without each rule. The comparison is still between equal inputs.

### Checks on KiCad

| Claim | Result |
|---|---|
| A placement rule area has three sources: sheet name, component class and group. | **Confirmed** in the 10.0.9 source and manual. The file tokens are `sheetname`, `component_class` and `group` in `(placement (enabled yes) ...)`. |
| The first version is not known (both reports). | **Corrected in part.** The board format list gives "Component classes" at `20240928` and "Evolve placement rule areas file format" at `20241009`. Both are in the 9.0 development section. The first version with `group` stays unverified. |
| A sheet source includes child sheets. | **Confirmed.** The code on `master` uses `memberOfSheetOrChildren`. The 10.0.6 release note says "Allow nested sheets and groups as multichannel placement areas" (issue 24964). |
| KiCad DRC reports a part outside its area. | **No.** We ran KiCad 10.0.9 on a board with R1 and R2 outside the area and C1 inside. The default DRC gave no such violation. |
| A custom rule can do this check. | **Confirmed.** A `disallow footprint` rule with `memberOfGroup` and `!A.enclosedByArea` reported R1 and R2 and not C1. |
| Two areas can have the same source. | **Confirmed.** KiCad issue 22318 describes damage by Repeat Layout in this case. We did not check its present status. |

### Checks on papers and products

| Claim | Result |
|---|---|
| Cypress (ISPD 2025), five large boards: the crossing term changes the mean crossing cost to 0.31 and wirelength to 1.13. Orientation then gives 0.27 and 1.05. | **Confirmed** in Table 5. These are placement figures, not routed results. Orientation made the crossing cost worse on B3 and B4. |
| Cypress: a better crossing cost does not always give better routing. | **Confirmed.** NS-Place+ had 6.3 times more crossings than NS-Place but 1.6 times better routability. The authors give legalization as the cause. |
| The Cypress license is not verified (both reports). | **Corrected.** The `LICENSE` file starts with Apache License 2.0. We did not read all 256 lines. |
| NS-Place (ASP-DAC 2022), 14 boards: up to 25% less routed length, up to 50% fewer vias, 79% fewer DRC violations. | **Confirmed** in the abstract. The text gives lower means against manual placement: 10% less length and 18% fewer vias. |
| ModuPlace (DAC 2026): block constraint graphs improve routed results. | **Confirmed as the authors' result:** 17.14% less length and 40.51% fewer vias than SA-PCB, after routing. The model learned from 426 expert placements. |
| Analog signal-flow term (ICCAD 2020), two chips. | **Confirmed.** SNDR rose from 61.4 to 63.6 dB and from 59.6 to 66.3 dB. Routed length rose from 2909 to 3154 µm and from 3004 to 3580 µm. These are chips, not boards. |
| Quilter reads KiCad rule areas as placement regions. | **Confirmed, with a limit.** The user must clear all keepout items and add the parts by hand in Quilter. Its documents do not mention the KiCad placement source. |
| Altium rooms keep objects inside or outside an area. | **Confirmed** in the Altium documentation. |
| KiCad Routing Tools has a floorplan check, an order of stages and an emitter. | **Confirmed** in `docs/floorplan-intent.md` at `3be4f1df`. `check_floorplan.py` returns code 4 for a violation. The file has `chains[]` with ordered stages. |

### A small measurement of pin-group side

`work/pin_group_facing.py` reads boards that a person placed. A group is three or more shared signal nets between a chip and one other part.
The script asks if the group sits on the side of the chip that faces the other part, within 45 degrees. A random quarter turn gives 25%.

| Set | Human placement | HyperRoute placement |
|---|---|---|
| 16 boards with groups (38 boards read) | 166 of 317 groups (52%) | not run |
| 4 boards that HyperRoute placed fully | 27 of 49 (55%) | 22 of 49 (45%) |

The result by board is mixed. On `tigard` it changes from 19 to 11 of 29. On `lvds_converter_dualclk` it changes from 0 to 3 of 4.
The first row shows that designers use the pin side. The second row is too small for a conclusion. No row shows an effect on routing.

## 3. Conflicts

| Advice | Contrary evidence |
|---|---|
| A diagram gives a layout with less risk (the page). | No source that we found measures this. IPC public scopes name placement as a subject, but we found no clause that requires a block diagram. |
| Keep the signal path straight and in order. | The ICCAD 2024 analog paper says that a Z shape or a half circle "does not necessarily degrade performance". A path that crosses itself is the problem. |
| Fewer crossings make a board easier to route. | Cypress and NS-Place show cases where a better early measure gives a worse routed result. Item 46 has a similar case for wirelength. |
| A region is a hard limit (Quilter, Altium rooms). | KiCad uses the area to repeat a layout and does not check it. Item 46 selects soft regions because real blocks can interlock. |
| Make the first diagram from the board or the netlist (Quilter "Generate Regions"). | KiCad Routing Tools warns that intent from a damaged board makes the damage a requirement. |

## 4. Proposed plan items

Best first. No item changes the default routing.

### A. Check every floorplan rule on any board, and name each rule that has no check

**Why.** A user can write a rule that has no effect, and the command returns `ok: true`. The impossible 0.01 mm rule in section 2 proves this.
Item 302 adds forces for these rules. It says that the final check reads them, but that check reads only rules that touch a movable edge connector.
The checks of item 102 (loop, order, crystal, radio, foreign parts) have no command option.

**Do.**
- In `verify_placement_legality()` (`src/placer.cpp`), call `evaluate_part_floorplan_rules()` for all `part_rules`. Keep the connector rules in the search as they are.
- Add `--check-floorplan FILE` for a read-only check of a placed board. Report blocks, keep-away, adjacency distance, connectors and part rules, with the measured value and the limit.
- Add an optional `intent` object to the floorplan file for the fields of `PlacementIntent` (`include/kr/board_audit.hpp:632`).
- Give each rule one state: `met`, `not_met` or `not_checked` with a reason.
- Copy `ref_globs`, `sheet_names` and `group_names` into the region hint in `to_infer_floorplan_hint()`, after the references are resolved.

**Tests.** One passing and one failing fixture for each rule type, on a movable part, a fixed part and a connector. A block by glob, sheet, group or reference gives the same members. The check does not change the board file.

**Done when.** The 0.01 mm rule gives `not_met` and a non-zero exit code on the USB-C board. Each rule in the file has a state in the report. Placement without a floorplan is byte-identical.

**Kill criterion.** None for the check, because it corrects a silent result. If item 302 lands first and includes this check, close this item and keep only `--check-floorplan`.

### B. Use KiCad placement rule areas as block regions

**Why.** A KiCad 10 user can draw a region and connect it to a sheet, a component class or a group. This is a native form of the placement diagram.
HyperRoute reads one of the three sources and uses none. The KiCad DRC does not report a part outside the area.
The evidence for demand is small: 1 of 88 tracked boards has active areas.

**Do.**
- In `src/placement_io.cpp`, read `component_class` and `group`, and read the component classes of each footprint. A sheet source includes its child sheets.
- Do not set `is_placement_rule_area` for an area that only forbids footprints (line 1536).
- In `src/place_route_loop.cpp`, make one block for each active area. Use the polygon, not only its box, and the layers for the side.
- Add `--rule-areas off|soft|hard`. Start with `soft`, because KiCad does not enforce the area and item 46 uses soft regions. A block in the floorplan file has priority.
- Report two areas with the same source, an area without parts and an area that is too small.
- Optionally write a `.kicad_dru` rule for each hard area, so that KiCad makes the same check.

**Tests.** One fixture for each source type, a nested sheet, a polygon that is not a rectangle, a back-side area, a disabled area and two areas with one source. Compare the reported parts with KiCad 10.0.9 DRC and the custom rule.

**Done when.** The group in the section 2 test is in its area with `hard`, or the report gives the reason. HyperRoute and KiCad name the same outside parts on each fixture. Boards without active areas are byte-identical.

**Kill criterion.** If `soft` loses routed connections on two or more fixtures or boards against `off`, make `off` the default and record the result.

### C. Write the inferred blocks as a floorplan file that a user can edit

**Why.** The placer infers blocks, adjacency and keep-away distances, but the user can only read them in a report with a different format. To correct one block, the user must write the full file by hand.
Agreement with the labels is 74.2%, so corrections are usual. Quilter and KiCad Routing Tools both write a first set of regions for the user to edit.

**Do.**
- Add `serialize_floorplan_json(FloorplanSpec)` in `src/placer.cpp`, and `--floorplan-out FILE`.
- Fill it from `merge_region_rules_into_floorplan()` (`src/place_route_loop.cpp:339`). Give the blocks clear names without the `__kr_reg_` prefix.
- Do not write positions or target boxes from movable parts. Item 46 forbids this, and KiCad Routing Tools gives the same warning.
- Add an optional `source` text to each block and rule: `user`, `kicad_group`, `sheet` or `inferred`. The placer does not use it.
- When the file comes back, do not infer a second block for a part that has one.

**Tests.** Write, read and write again: the two files are byte-identical. Input order does not change the file. Placement from the written file equals placement from the inferred rules on the demo boards. Move one part to another block and check that only its rules change.

**Done when.** The round trip passes on the eight demo boards, and the user guide shows how to correct one block.

**Kill criterion.** If the schema cannot hold an inferred rule without loss, list the rule and stop. Do not write a file that gives a different placement without a message.

### D. Show pin groups and buses in the floorplan picture and report

**Why.** Pin groups and buses are the main content of the diagram on the page. The SVG has blocks but no pins and no lines (`src/floorplan_svg.cpp`).
Designers put 52% of 317 pin groups on the side that faces the connected part, against 25% by chance.

**Do.**
- Make pin groups from the shared signal nets of two parts and from `cluster_buses()`. Leave out power and ground rails.
- For each group, report the chip, the pins, the package side, the connected part, the angle and the crossings.
- Report the width that a bus needs: the sum of track widths and clearances from its net class. Call it an estimate.
- In the SVG, draw a mark for each pin group and one line for each bus, with the net count. Add an option to turn the layer off.

**Tests.** A chip with one bus on each side, at four angles and on both board sides. A group round all sides has no side. Repeated output is byte-identical. The option does not change placement.

**Done when.** The report agrees with hand labels on one simple and one dense board. The picture stays readable on both. If it does not, show only the largest groups and say how many are hidden.

**Kill criterion.** If the pin side has no relation with routed vias or open connections in the trial of item E, keep the picture and remove the angle from the report.

### E. Try a crossing term and a pin-side term in the placement refiner

**Why.** The refiner turns and swaps parts by wirelength only. It counts bus crossings but uses them only for listed swaps (item 125).
In Cypress, a crossing term with orientation cut the crossing cost to 0.27 with 5% more wirelength. That table has no routed result, so this is a trial and not a known gain.

**Do.**
- Add an optional cost to `refine_placement_impl()`: exact bus crossings, and then the pin-side angle as a separate option. Both have the weight 0 by default.
- Select the weights on half of the boards and check them on the other half, with the method of item 300.
- Route each candidate with `tools/placement_eval.py`. Compare only legal placements.

**Tests.** The result is the same at one and four threads and for each input order. Weight 0 is byte-identical. A reversed bus fixture gets fewer crossings without a new overlap.

**Done when.** The report gives open connections, vias, length and new DRC violations for each board with three seeds, for no term, crossings only and both terms.

**Kill criterion.** If the check half does not have fewer vias at an equal or better number of routed connections, keep both weights at 0 and record the table.

### Considered and not proposed

- **A force for the order of blocks.** An adjacency rule with `max_distance_um` between each two neighbors already holds a chain together. The only clean measurement is on two chips, and another paper disputes a straight path. Item A makes the order check available first.
- **Read a photograph or a sketch.** We found no measured accuracy for this input.
- **Read IDF, IDX or IPC-2581 for placement intent.** We found no evidence that these formats hold pin groups or signal order.

## 5. Not verified

- The content of the two photographs on the page. We read only the text.
- The full text of IPC-2221C, IPC-2222B, IPC-7351 and IPC-D-325A. The reports used public scopes and contents lists. The 1.5 mm part-to-edge figure is from the 1998 edition of IPC-2221 and is not a default.
- The first KiCad version that wrote a `group` source, and the present status of KiCad issues 22318 and 19068.
- The storage format of rooms and bundles in Cadence Allegro, and what it does with a part outside its room. We found only one sentence that says that Allegro X AI obeys rooms.
- Hier-RTLMP, Chiplet3D, bus-pin floorplanning, atopile, JITX, tscircuit, Zuken, Siemens, Flux, DeepPCB and Circuit Mind. We did not open their sources. No proposed item uses them.
- The NS-Place results for boards PCB2 and PCB12 in the follow-up report.
- A correlation between pin-group side and routed results. No source gave one, and our script did not route.
- The pin-side figures depend on our limits: three nets, 45 degrees and a filter by net name for power rails. We did not vary them.
- `--place all` stops on `watchy`, `orangecrab_ext_pll`, `ulx3s` and `glasgow_revC` because two parts have the same reference (`src/placer.cpp:3229`). A text search found no plan item for this. It is outside this subject.
