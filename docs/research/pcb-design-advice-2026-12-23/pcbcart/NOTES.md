# PCBCart, "Ten rules of PCB design": research notes

Date: 23 December 2026. HyperRoute source: commit `31745b34`, read only.
Page: https://www.pcbcart.com/article/content/rules-of-PCB-design.html. The full text is in `page.json`.
Research run: `trun_a9856c03704240289d397bbfc77b076d`, processor `pro`, one run. There was no follow-up run.

**The page has less than the task expected.** It has ten short rules and almost no numbers.
It does not contain part spacing, solder process orientation, trace width values, separation of analog and power parts, or thermal rules.
I took these subjects from other pages of the same company and from primary sources. Table 1b shows them separately.

## 1. Advice list

### 1a. The ten rules on the page

| Rule | Advice | HyperRoute today | Result |
|---|---|---|---|
| 1 | Use the grid spacing that matches the most components. | The placement grid is always 250 um (`include/kr/placer.hpp:163`). No command line option or plan key sets it. The routing grid has `--grid-um` and an automatic value. | **gap** (proposal 1) |
| 1 | More than one grid can cause errors in polygon fills. | KiCad fills the zones again. Item 191 checks slivers after the refill. | covered |
| 2 | Keep each path the shortest and most direct. | The router and the placer minimize length. Item 120 reports detours (`--detour-ratio`, `--detour-vias`). | covered |
| 3 | Use a power layer for power and ground. | `--auto-planes`, `--plane`, `--power-stage-pours`, stitching vias (items 68, 93, 192). Items 230 and 237 are open. | covered |
| 3 | Give sufficient ground return paths. | Item 140 checks return vias. The board audit reports split planes (`src/board_audit.cpp:39`). | covered |
| 4 | Group related components. | `src/region_infer.cpp` makes regions. The floorplan has blocks. Item 301 improves the result. | covered |
| 4 | Put the necessary test points with each group. | No check of test access exists today. | planned (items 264, 265) |
| 5 | Repeat the board on a panel. Ask the fabricator for the panel size. | No panel data exists today. | planned (item 268) |
| 6 | Use fewer different component values. | The tool does not select parts. | not applicable to a placer, router or auditor |
| 7 | Run the design rule check frequently. | The internal verifier runs after each route. `tools/kicad_roundtrip.py:1774` runs the KiCad check. | covered |
| 8 | Print clear function labels and test point labels. | No check finds a connector or a test point without a label. | gap, not proposed (see part 4) |
| 8 | Print the direction of components and connectors, also on the lower side. | Item 197 checks pin 1, polarity and connector polarity on both sides (`include/kr/semantic_silkscreen.hpp:21`). | covered |
| 9 | Do not omit decoupling capacitors. | The audit reports `net_uncoupled` and `decoupling_too_far` (`src/teardrops.cpp:2026`). | covered |
| 9 | Place them well (the page does not say this). | The placer does not use the decoupling rule. | planned (item 328) |
| 10 | Make the Gerber files and examine them before release. | `tools/fab_output_check.py:1782` compares Gerber and drill files with the netlist. `--write-package` writes a manifest (items 147, 167, 190, 270). | covered |
| 10 | Check the outline in the output files. | The manifest compares the outline between files. A check against the CAD outline is open. | planned (item 272) |

### 1b. Related rules, not on the page

| Advice | Source | HyperRoute today | Result |
|---|---|---|---|
| Minimum gap for each pair of package types | JLCPCB, Bittele, a different PCBCart page | One gap of 250 um between all courtyards (`include/kr/placer.hpp:162`, `src/placer.cpp:3571`) | **gap** (proposals 1 and 2) |
| Put ceramic capacitors parallel to a break line and away from edges, screws and connectors | Murata, KEMET, TDK, Samsung | No code and no plan item. A search for `MLCC` and `ceramic cap` finds nothing. | **gap** (proposal 3) |
| Distance between switching parts and analog parts | ROHM, for one circuit only | 8 mm and 5 mm, with no stated source (`include/kr/region_infer.hpp:191`) | **gap in the source of the values** (proposal 4) |
| Equal copper at the two pads of a small part | IPC conference paper, qualitative only | None today | planned (item 266) |
| Distance between parts and the panel edge | Bittele, PCBCart | None today | planned (item 268) |
| Balance of copper between layers | Earlier report of 22 December | None today | planned (item 269) |
| Trace width from current | IPC-2152 | `--net-current`, `--temp-rise-c` (`include/kr/current_sizing.hpp:4`) | covered |
| Keep hot parts away from sensitive parts | No general distance found | The thermal term uses the limit of each part (`include/kr/thermal_placement.hpp:52`) | covered, if the part data has a limit |
| Thermal relief spokes | No general value found | Spoke checks and solid connections exist (items 68, 93, 126) | covered |
| Part direction for wave solder, solder thieves | Power Integrations, PCBCart, Bittele | No code and no plan item | gap, not proposed (see part 4) |
| Mass limit for parts on the second side | Materials Transactions 47(6), 2006 | No code. The part data has no mass. | gap, not proposed (see part 4) |

### 1c. Measurement on board files

I wrote two read-only scripts: `scratch/measure_boards.py` and `scratch/pair_gaps.py`. They read the placement in the board files. They did not run HyperRoute.
The boards are the 8 KiCad demos, the KRT corpus and the 8 real hold-out boards.

**Courtyard gap.** I used the 16 boards that have 40 or more parts with a courtyard and a turn that is a multiple of 90 degrees.
I used the box test of the placer. For `StickHub`, only 48 of 94 parts met this condition.

- 855 of 1,720 parts (50%) are nearer than 250 um to a different courtyard on the same side. The current placer cannot make these arrangements with parts that it moves.
- 741 parts are in a pair whose boxes do not overlap and whose gap is 0 to 250 um. KiCad accepts these pairs by default.
- The largest shares are on dense boards: watchy 74 of 76, rp2350 55 of 57, StickHub 45 of 48, orangecrab 117 of 150, ulx3s 169 of 217, glasgow 202 of 263, tinytracker 43 of 56.
- 280 parts are in a pair whose boxes overlap. A box is larger than a courtyard that is not a rectangle, so this is not a count of KiCad errors.

**Placement grid.** No single grid agrees with the boards. I let each board have its own grid origin.
A 0.25 mm grid holds 1% to 39% of the parts. A 0.635 mm grid holds 91% on `splitflap_driver` and 77% on `flat_hierarchy`.
A 0.05 mm grid holds 94% on `glasgow_revC` and 62% on `StickHub`.

**Package pairs against the JLCPCB table.** I measured from pad to pad, for pairs within 2 mm.

| Pair | Pairs | Below the JLCPCB value |
|---|---:|---:|
| QFN to chip part (1.0 mm) | 115 | 62 (54%) |
| BGA to chip part (1.0 mm) | 46 | 21 (46%) |
| All other pairs | 1,615 | 10 (0.6%) |

**Chip capacitors.** 471 chip capacitors on 19 boards. I counted one of the four `fb_t2q` files.

| Distance from pad to board edge | Capacitors | More than 45 degrees from parallel | Of these, 0805 or larger |
|---|---:|---:|---:|
| Less than 2 mm | 26 | 17 | 2 |
| Less than 5 mm | 81 | 39 | 5 |
| Less than 10 mm | 190 | 92 | 15 |

57 capacitors are within 10 mm of the edge of a hole of 2 mm or more.

## 2. Source check

I opened each source in this table. The text is in `sources/`.

| Claim | Result |
|---|---|
| JLCPCB gives 0.15 mm for 0402 to 0402, 1.0 mm for QFN or BGA to a chip part, 2.0 mm for BGA to BGA | Confirmed. Page date 9 September 2026. The values are "recommended". The picture that shows how to measure is not text, so I did not verify the measurement boundary. |
| Bittele gives 40 mil between passive parts, 100 mil for QFN and QFP, 125 mil from BGA to most parts, 250 mil from BGA to QFN, QFP and BGA | Confirmed. Guide dated 2025. It measures from the pad or the body, the smaller distance. |
| Bittele gives 3.18 mm to the edge on the top side and 7.62 mm on the second side | Confirmed, for automatic assembly. |
| KiCad library courtyard excess is 0.25 mm, 0.15 mm for very small parts, 0.5 mm for connectors, 1.0 mm for BGA | Confirmed in KLC rule F5.3. |
| The default KiCad courtyard gap is 0 | Confirmed. The default rule adds `COURTYARD_CLEARANCE_CONSTRAINT` in `pcbnew/drc/drc_engine.cpp:236` with no larger value. I used a local copy of the KiCad source, commit `e432beac`, 29 October 2026. |
| KiCad 10 has a custom rule `courtyard_clearance` | Confirmed in the KiCad 10 manual, with a 2 mm example between an analog class and a digital class. |
| Murata gives 10 mm or more from edges, screw holes and connectors | Confirmed, but Murata writes "for example". |
| Murata gives 500 and 1,000 microstrain | Confirmed as values that customers use. They are not limits from Murata. |
| Parallel to the break line is better | Confirmed at Murata, KEMET and TDK. Samsung says that place and direction have an effect. Murata adds that this is not valid for a cutting disc, because the stress is then diagonal. |
| 0201 parts: 17,400 ppm defects parallel to oven travel and 6,563 ppm perpendicular | Confirmed. The count includes all solder defects, not only lifted parts. The test used the worst conditions. |
| The report says that 30 g/in2 is a tin-lead rule and not a verified lead-free limit | **Partly wrong.** The 2006 paper selects 30 g/in2 for lead-free solder and 40 g/in2 for tin-lead, each with a safety factor of 2. No lead-free part fell at 60 or less in that study. |
| Power Integrations requires the InSOP-24 leads perpendicular to the travel direction | Confirmed in AN-79, for that package only. |
| Analog Devices: a split ground plane usually does more harm than good | Confirmed in AN-1142. It also says "it depends". |
| ROHM gives 10 mm between noise sources and a sensitive path | Confirmed, but only for the path from the feedback pin to its divider, from the inductor and the diode. |
| JLCPCB silkscreen: height 1.0 mm, line 0.15 mm, gap 0.15 mm to the mask opening | Confirmed. Updated 8 December 2026. A finer process permits 0.8 mm. |
| TI requires fly-by topology for DDR4 | Confirmed in SPRAD06C. |
| TI SLUA271C recommends solid connections and not spokes for an exposed pad | **Not found** in the text that I read. |

## 3. Conflicts

I do not select a side in these conflicts. A measurement must decide.

1. **Part gap.** For two 0402 parts, JLCPCB gives 0.15 mm and Bittele gives 1.016 mm. PCBCart gives 1.25 mm on one page (2016) and 0.2 mm to 0.5 mm on a different page (2026).
   This agrees with the plan: it already refuses a general courtyard table, because the supplier figures do not agree.
2. **Short decoupling path against QFN access.** Item 328 puts the capacitor at the supply pin. JLCPCB asks for 1.0 mm between a QFN and a chip part. On the board files, 54% of the near pairs are below that value.
3. **Shortest path.** Rule 2 is not correct for each net. DDR4 needs a fly-by topology and equal lengths. Sense connections and return paths also need a different rule. Items 69, 141 and 194 cover these nets.
4. **Direction of chip parts.** The wave solder rule of PCBCart puts the long axis perpendicular to the travel direction. The 0201 reflow test agrees. The capacitor rule puts the long axis parallel to the break line. The two rules can disagree on one board.
5. **Distance from a break line.** Murata gives 10 mm as an example. Bittele gives 3.18 mm for the top side. PCBCart gives 3 mm. Only the Murata value is about capacitor cracks.
6. **Ground split.** AN-1142 is against a split in most cases. The research report cites AN-136 for separate signal and power grounds in switching regulators. I did not open AN-136.
7. **Silkscreen height.** The HyperRoute audit uses 0.8 mm (`include/kr/board_audit.hpp:417`). KiCad also uses 0.8 mm by default. The standard JLCPCB process needs 1.0 mm. Item 263 can carry this value in a profile.

## 4. Proposed plan items

### Proposal 1. Take the courtyard gap and the placement grid from the board or the user

**Why.** The placer adds 250 um between all courtyards and puts parts on a 250 um grid (`include/kr/placer.hpp:162` and `:163`).
No option changes these values, and the code gives no source for them. `src/dru_rules.cpp` does not read the KiCad rule `courtyard_clearance`. The word `courtyard` is not in that file.
A KiCad library courtyard already contains 0.15 mm to 1.0 mm of space, and the KiCad default gap is 0.
On 16 boards, 855 of 1,720 parts (50%) are nearer than 250 um to a different courtyard. On seven dense boards the share is 77% to 97%.
`StickHub` is one of these boards, and item 299 left its part `J8` without a position. The gap is a possible cause. I did not test this.

**Do.**
- Read `courtyard_clearance` in `src/dru_rules.cpp`. Use the KiCad value for each pair of parts in `build_placer_board_from_placement()` (`src/place_route_loop.cpp:894`).
- Add an option for the gap and an option for the grid in `src/cli.cpp`. A board rule is the minimum. The user value can be larger.
- Use the same value in the legalizer, in `src/channel_arrays.cpp`, in `src/thermal_placement.cpp` and in `verify_placement_legality()`.
- Write both values and their source in the placement report. Give a different message for an overlap and for a gap that is too small.
- Keep 250 um as the default for both values until the trial is complete.
- Trial: test gaps of 0, 100 and 250 um and grids of 50, 100 and 250 um. Use the eight demos, the method of item 178 and three seeds.

**Tests.** A pair at each side of the limit. A board rule for one pair only. A gap of 0 that permits contact and refuses overlap. The defaults give the same bytes as before. One thread and four threads give the same result.

**Done when.** The options and the board rule work. The trial record gives the legal parts, the routed connections, the length and the new KiCad violations for each value.
The default changes only if no board loses a connection and at least one board improves.

**Kill criterion.** If no value improves a board in the trial, keep the defaults and keep only the options and the board rule.

### Proposal 2. Check the gap between package types against a named assembler profile

**Why.** One courtyard gap is too large for small chip parts and too small for a QFN or a BGA.
JLCPCB gives 0.15 mm between 0402 parts and 1.0 mm between a QFN and a chip part. Two KiCad courtyards in contact give about 0.3 mm and 0.4 mm.
On 20 board files, 83 of 161 near pairs of a QFN or a BGA with a chip part are below the JLCPCB value. For all other pairs, 10 of 1,615 are below.
Thus the check gives few findings outside the pairs that matter. The suppliers do not agree, so the table must belong to one named assembler.

**Do.**
- Add an assembler profile with the page, the date, the package pairs, the gaps and the measurement boundary. Use the profile format of item 263.
- Get the package type from the footprint name and the pads. Report a part of unknown type as not assessed.
- Add a class to `src/assembly_placement_audit.cpp` that measures from the pad or the body. Report the pair, the distance, the limit and the source.
- Give no finding without a profile. Add a placement cost only after the audit has a record.
- Let item 328 have priority for a decoupling capacitor, and report the conflict.

**Tests.** Each pair type at both sides of its limit. A part on the other side. A part turned by 45 degrees. An unknown footprint. No profile gives the same report as before.

**Done when.** The audit gives the count for each pair type on the 29 boards with one profile. A person confirms the measurement boundary from the supplier picture.

**Kill criterion.** If the package type is wrong for more than 5% of a labeled sample, keep the check for named parts only. The 5% is a proposal and has no source.

### Proposal 3. Report ceramic capacitors that a board break or a screw can crack

**Why.** Murata, KEMET, TDK and Samsung say that the position and the direction near a break line change the stress. A crack can cause a short circuit.
HyperRoute has no check and no plan item for this. Item 268 keeps parts out of the panel edge, but it does not look at the direction or at the capacitor type.
On 19 boards, 81 of 471 chip capacitors are within 5 mm of the edge. 39 of these are more than 45 degrees from parallel. Five of the 39 are 0805 or larger.
A rule with the distance only is too wide: 190 capacitors (40%) are within the 10 mm of the Murata example.

**Do.**
- Find two-pad chip capacitors in `src/assembly_placement_audit.cpp`. Measure the distance and the angle to the nearest break line, screw hole and connector.
- Take the break lines and the separation method from the panel profile of item 268. Without a profile, report the board edge as a possible break line, as a note only.
- Do not use the direction rule for a cutting disc. Murata says that it is not valid there.
- Make the distance, the angle and the smallest size configurable. Use 10 mm with the Murata source as the distance. I found no source for a size limit, so include all sizes by default.
- Sort the findings: near and perpendicular first.
- Later, add a small placement cost for the direction. Do not move a decoupling capacitor away from its pin for this cost.

**Tests.** Parallel and perpendicular parts at both sides of the limit. A curved edge. A slot between the part and the edge. A resistor gives no finding. A cutting disc gives no direction finding.

**Done when.** The audit gives a list for the 29 boards. Each finding has the distance, the angle, the limit and the source. The text says that this is a risk and not a failure rate.

**Kill criterion.** If the default gives a finding for more than 25% of the capacitors on the 29 boards, use only the perpendicular parts. The 25% is a proposal and has no source.

### Proposal 4. Give the inferred distances between regions a source and an option

**Why.** The placer uses 8 mm between switching and analog regions and 5 mm for three other pairs (`include/kr/region_infer.hpp:191` to `:194`).
The header and the plan give no source. A user can change a distance only with a floorplan file.
I found no source with a general distance. ROHM gives 10 mm, but only from the inductor and the diode to the feedback divider path. Analog Devices recommends separation by placement and gives no distance.

**Do.**
- Label the four values as assumptions in the placement report and in the user guide.
- Add one option or plan key for each value. A value of 0 turns the rule off.
- Report the distance that each pair of regions has after placement.
- Measure the distance between the same pairs on the labeled boards of item 47.

**Tests.** The defaults give the same placement bytes. A value of 0 removes the force. A floorplan value has priority.

**Done when.** The report shows each value, its source and the result. The record gives the distances on the labeled boards.

**Kill criterion.** If the labeled boards have fewer than ten pairs of these regions, do not change a default. Keep the labels and the options.

### Gaps that I do not propose

- **Labels for connectors and test points.** Rule 8 asks for them. I found no primary source that makes them necessary, and a tool cannot know the correct text.
- **Wave solder direction and solder thieves.** The rules are real but apply to one process and to named packages. They need the travel direction from the user. Add them when a user needs a wave process.
- **Mass on the second side.** The limit has a good source, but no board file or part data gives the mass. The placer also does not change the side of a part by default.
- **Direction of 0201 parts in the oven.** One test shows a large effect, but the board file does not give the oven direction.

## 5. Not verified

- IPC-7351, IPC-7352, IPC-2221, IPC-2222, IPC-A-610 and IPC-7525. No official text was available, so no value here comes from them.
- The measurement boundary of the JLCPCB table, because it is a picture.
- That a gap below 250 um helps the placer. The board count shows only what is in the files. I did not run the placer.
- That the boards in the count had good assembly yield. Their files do not say this.
- The rate of capacitor cracks against distance. No vendor gave a curve. The Murata graph has no numbers in its text.
- A general gap from an SMD part to a connector or to a tall part, and the space for selective solder. The research run found none.
- Lifted 0402 and 0603 parts against unequal copper. The research run found no measurement.
- The report also cites Altium, AN-136, AN-1119, Infineon AN72845, SLOA122, KYOCERA AVX and the TDK land guide. I did not open these, and no proposal uses them.
