# Notes: numeric manufacturing limits (JLCPCB design rules page)

- Page: https://jlcpcb.com/blog/pcb-design-rules-best-practices. Published 28 October 2025, updated 16 December 2026. Read in full on 23 December 2026 (`page.json`).
- Capability page: https://jlcpcb.com/capabilities/pcb-capabilities. It shows no date. Read on 23 December 2026 (`capability.json`).
- HyperRoute: commit `31745b34`. The audit tests used the binary that was already in the local build folder (built 23 December 2026, 07:09). I started no C++ build and no routing run.
- Research run: `trun_a9856c0370424028aa658f9573fafc40`, one run, processor `pro`. I made no follow-up run.
- Evidence: `evidence/audit-evidence.tgz` (test boards and JSON reports), `scan_boards.py` (counts), `src/` (source pages).

## Main result

The page is not a safe source for limits. Its values for 2-layer boards, annular rings and current widths do not agree with the capability page or with IPC-2221.

HyperRoute has a larger problem than the page. I measured four errors in the fabrication audit:

1. The audit of a `.kicad_pcb` file does not compare track width or copper spacing with the profile. A board with 0.05 mm tracks and a 0.05 mm gap gets `complete-clean` with `--fab-profile jlcpcb_2l_standard`. The limit in that profile is 0.127 mm.
2. The JLCPCB profiles reject vias that JLCPCB accepts: 245 vias on 6 of the 29 boards. The capability page rejects none of them.
3. Copper weight does not change a limit. A 2 oz board with 0.15 mm tracks gets `complete-clean`. The JLCPCB limit is 0.16 mm.
4. Without `--fab-profile`, the report of a 2-layer board names `jlcpcb_2l_standard`, but the audit uses the limits of `2026-standard-multilayer`.

## 1. Advice list

"Audit" means `--audit-board`. "Capability" means the JLCPCB capability page.

### Numeric manufacturing advice

| Advice on the page | HyperRoute today | Result |
|---|---|---|
| Trace and space: 5/5 mil (0.127 mm) for 1-2 layers, 3.5/3.5 mil (0.09 mm) for 4 or more layers | The profiles hold 127 and 90 um (`src/copperhead_parity.cpp:1352`, `:1361`). Only the Gerber audit uses them (`src/fab_profile_audit.cpp:1890`, `:2158`). The board audit does not | **gap** (items 1 and 2) |
| Set the DRC to the manufacturer limits | KiCad board rules are read and obeyed. A profile does not raise a board rule that is too low | **gap** (item 1) |
| Minimum via hole: 0.3 mm for 1-2 layers, 0.15 or 0.2 mm for 4-6 layers, 0.15 mm for 8-20 layers | Checked (`src/fab_profile_audit.cpp:1513`), but with values that do not agree with capability | **gap** in the values (item 2) |
| Minimum annular ring: 0.13 mm (1-2 layers), 0.10 mm (4 or more layers) | Component holes: 150 um in each profile (`include/kr/fab_profile_audit.hpp:81`, `src/fab_profile_audit.cpp:74`). Vias: no ring check in the audit. `src/preflight.cpp:96` checks the board rule only | **gap** (items 1 and 2) |
| Via-in-pad (POFV): not supported for 1-2 layers, free for 6 or more layers | Item 267 is done. Each JLCPCB profile offers type VII, also for 2 layers (`src/fab_profile_audit.cpp:91`) | covered. See Conflicts |
| Solder mask clearance (no number) | The mask strip between openings must be 100 um or more (`include/kr/board_audit.hpp:415`). The value does not change with color or copper weight, and the CLI has no option for it | covered, but the condition is a **gap** (item 3) |
| Trace width from current, with a table for a rise of about 10 C | IPC-2152 model for each layer (`include/kr/current_sizing.hpp:44-50`). It does not use the table | covered |
| Internal traces must be wider than external traces | Inner cooling factor 0.85 (`include/kr/current_sizing.hpp:50`) | covered |
| Use 2 oz copper for high current | Advisory in `include/kr/workflow_parity.hpp:137` (item 126) | covered |
| Track width changes by about 20% (or 10%) in manufacture | No width tolerance in the current sizing or in the impedance solver | **gap** (item 5) |
| Spacing from voltage | Items 246 (done), 247 to 253 (open) | planned (item 247) |
| Component spacing for assembly machines (no number) | Courtyard check with a 250 um margin (`include/kr/placer.hpp:162`) | covered |
| Fiducial marks | Item 268 | planned (item 268) |

The page gives no number for aspect ratio, mask strip, silkscreen, edge clearance or copper balance. The state of these subjects is:

| Subject | HyperRoute today | Result |
|---|---|---|
| Aspect ratio | Default limit 8, advisory, configurable (`include/kr/teardrops.hpp:189`, item 158) | covered |
| Silkscreen | Text height 0.8 mm, pad distance 0.15 mm (`include/kr/board_audit.hpp:416-417`). JLCPCB gives 1.0 mm and 0.15 mm. No line width check | partly covered (item 2) |
| Edge clearance | The router uses 0.5 mm (`include/kr/router.hpp:100`). The profile has no edge value | **gap** in the audit (item 1) |
| Copper balance | Item 269 | planned (item 269) |

### Layout advice

| Advice on the page | HyperRoute today | Result |
|---|---|---|
| Lock connectors, holes and the outline first | Locked parts and connector rules in the placer. Item 305 adds curved edges | covered |
| Keep parts of one function together. Keep analog, digital and power apart | Region inference (`include/kr/region_infer.hpp:43`) | covered. Item 301 is open |
| Decoupling capacitor next to each supply pin | Audit limit 10 mm (`include/kr/teardrops.hpp:277`). Item 328 changes the placement | planned (item 328) |
| Short tracks, 45 degree turns, no 90 degree turns | Octilinear search and an acute-angle check (`include/kr/board_audit.hpp:354`) | covered |
| Few vias on fast tracks | Via cost (`include/kr/router.hpp:151`) | covered |
| Solid ground plane, no fast track across a split | Reference split audit (`include/kr/board_audit.hpp:228`) | covered |
| 3W distance between parallel fast tracks | Crosstalk check is deferred (`src/diff_pair_inspector.cpp:1662`). Item 142 lists parallel-run limits as a probable gap | planned (item 142) |
| Impedance from the stackup | `solve_impedance` (`include/kr/board_audit.hpp:174`) | covered |
| Differential pairs: equal length, constant gap, symmetrical vias | Skew check (`include/kr/diff_pair_inspector.hpp:314`) and via asymmetry (`include/kr/diff_channel_audit.hpp:89`) | covered |
| Polarized parts in one direction | No check found. The page gives no measured benefit | not verified as useful. No item proposed |
| Schematic rules, ERC, net names, symbols, notes | Out of scope (`docs/PLAN.md:767`) | not applicable |
| Ferrite beads, shield cans, bulk capacitor values, footprint check against the datasheet | Part selection | not applicable |

### Each number that differs

All values are for 1 oz copper unless the row says otherwise.

| Limit | Page | Capability page | HyperRoute | Effect in HyperRoute |
|---|---|---|---|---|
| Trace and space, 2 layers | 0.127 mm | 0.10 mm | 0.127 mm | Too strict |
| Trace and space, multilayer | 0.09 mm | 0.09 mm (0.076 mm in a BGA fan-out) | 0.09 mm | Agrees |
| Trace and space, 2 oz, 2 layers | none | 0.16 mm | 0.127 mm in the audit. 0.20 mm in a function that no command uses | **Too loose** |
| Trace and space, 2 oz, multilayer | none | 0.15 mm | 0.09 mm in the audit | **Too loose** |
| Trace and space, 2.5 / 3.5 / 4.5 oz, 2 layers | none | 0.20 / 0.25 / 0.30 mm | 0.20 (2 oz), 0.254 (3 oz), 0.30 mm (4 oz) (`src/dru_rules.cpp:924`) | Different weight steps |
| Via hole and diameter, 2 layers | 0.3 mm hole | 0.15 / 0.25 mm. Preferred hole 0.2 mm | `jlcpcb_2l_standard`: 0.30 / 0.45 mm. `2026-standard-2layer`: 0.20 / 0.35 mm | Too strict |
| Via hole and diameter, 4 and 6 layers | 0.15 or 0.2 mm hole | 0.15 / 0.25 mm | 0.20 / 0.40 mm | Too strict |
| Via hole and diameter, 8 layers | 0.15 mm hole | 0.15 / 0.25 mm | 0.15 / 0.30 mm | Diameter too strict |
| Via ring | 0.13 / 0.10 mm (the page does not name the hole type) | 0.05 mm (diameter is hole + 0.1 mm). Preferred 0.075 mm | No check. A 0.40 mm hole in a 0.45 mm via (ring 0.025 mm) passes | **Too loose** |
| Component hole ring, 2 layers | 0.13 mm | 0.18 mm minimum, 0.25 mm recommended | 0.15 mm | **Too loose** |
| Component hole ring, multilayer | 0.10 mm | 0.15 mm minimum, 0.20 mm recommended | 0.15 mm | Agrees with the minimum |
| Component hole ring, 2 oz | none | 0.254 mm | 0.15 mm | **Too loose** |
| Component hole to track | none | 0.28 mm minimum, 0.35 mm recommended | 0.28 mm | Agrees with the minimum |
| Extra cost for small vias | none | Hole 0.15 mm or less, or hole 0.2-0.25 mm with a diameter below 0.45 mm | The 2-layer profile starts at holes below 0.30 mm, and at 0.30 mm with a diameter below 0.45 mm (`src/fab_profile_audit.cpp:75`) | Reports extra cost that the page does not state |
| Unplated hole | none | 0.50 mm minimum | 0.15 mm (`include/kr/teardrops.hpp:187`) | **Too loose** |
| Copper to a routed edge / V-cut edge | none | 0.20 / 0.40 mm | No profile value | **No check** |
| Mask strip | none | Pad spacing 0.10 mm. Black and white 0.13 mm. 2 oz 0.20 mm | 0.10 mm for each color and weight | **Too loose** for black, white and 2 oz |
| Silkscreen text height / line width | none | 1.0 / 0.15 mm | 0.8 mm / no check | Too loose |

These values agree: via hole to via hole 0.20 mm, component hole to hole 0.45 mm, inner component hole to copper 0.30 mm, NPTH to copper 0.20 mm and via hole to track 0.20 mm.

The `floor` of each JLCPCB profile has five values. The fifth value is the hole clearance (254, 200 or 180 um). `src/cli.cpp:3234-3237` copies only the first four, so the audit does not use the fifth value.

### Counts on the 29 public boards

`scan_boards.py` read the original copper. I ran the real audit on 8 of the boards. The via counts agreed exactly.

| Check | Present profile | Capability page |
|---|---|---|
| Vias rejected | 245 on 6 boards | 0 |
| Component hole ring below the limit | 6 on 2 boards | 33 on 3 boards |
| Component hole ring below the recommended value | no check | 153 on 6 boards |

- The 245 vias: `fb_t2q_human` 119, `orangecrab_ext_pll` 77, `rp2350_fpga_eensy_prePlane` 20, `fb_t2q_pairs2` 11, `fb_t2q_fresh` 9, `fb_t2q_pairs` 9. The four `fb_t2q` files share a source design, so they are not independent.
- `complex_hierarchy` has 27 component holes with a ring between 0.15 and 0.18 mm. The audit reports none.
- 10 of the 29 boards have no copper thickness in the file. No board has 2 oz copper.

## 2. Source check

| Claim | Result |
|---|---|
| Capability values in the table above | Confirmed on the page. It has no date |
| Via ring of 0.05 mm | Confirmed. JLCPCB answer 548 (26 November 2024) gives the same calculation |
| JLCPCB mask strip 0.10 / 0.13 / 0.20 mm | Confirmed on two JLCPCB pages (26 December 2025 and 17 November 2026). A smaller strip is removed and the openings become one |
| Report: 19 of 20 entries in the current table are narrower than IPC-2221 | Confirmed by my own calculation. External 1 oz entries are 2% to 15% narrow from 1 A up, and the 0.5 A entry is 10% wide. Internal 1 oz entries are 15% to 39% narrow. External and internal 2 oz entries are 12% to 36% narrow. At 1 to 5 A, the internal 1 oz widths give a rise of 20 to 23 C in the formula, not 10 C |
| Report: median breakout 69.7 / 42.8 / 14.2 / 5.1 / 1.1% at rings of 4 / 5 / 6 / 7 / 8 mil | The numbers are in the source (Conductor Analysis Technologies). The source is a set of papers, most of them from 2000 and 2001. The spread is very large: 0 to 95.5% at 6 mil. Do not use it for a present supplier |
| Report: JLCPCB width tolerance of 20% | Confirmed |
| Report: Wuerth spacing by copper weight | Confirmed for the outer spacing (120/100, 180/160, 275/225, 390/320 um). The page also gives the final copper thickness for each foil |
| PCBWay ring by copper weight | Confirmed on the PCBWay page. At 35 um: via 5 mil, component hole 10 mil. At 70 um: via 7 mil, component hole 12 mil. The report did not give these values |
| OSH Park | Confirmed. Ring 5 mil (2 layers) and 4 mil (4 layers), hole 10 mil, edge 15 mil, mask strip 4 mil. The two OSH Park profiles agree for the via diameter and hole |
| Report: JLCPCB mask registration of 0.02 mm was not established | Incomplete. Two JLCPCB pages state +/-0.02 mm for laser imaging. It is a supplier claim, not a measurement |
| Report: exact KiCad defaults not verified | I read them in the KiCad 10 source (`board_design_settings.h`): track 0.2, via 0.5, hole 0.3, hole clearance 0.25, hole to hole 0.25, edge 0.5 mm. Minimum mask strip is 0, so KiCad does not join or check narrow strips until the user sets a value |
| Report: "IPC-6012EA aerospace addendum" | Wrong name. It is the automotive addendum (October 2021). The bow and twist limit of 0.75% is correct |
| Report: copper on one side gives 2 to 4 times more warpage | Confirmed (Bruno, 2016), for bare laminates of 100%/0% against 100%/50% |
| Report: warpage 2913 to 738 um with matched panel borders | Confirmed (SMTA, 2016). The two boards came from different factories, so the border is not the only change |
| Report: 10% copper balance in the iNEMI paper | Confirmed as a test condition. It is not a limit |

## 3. Conflicts

I did not select a side in these conflicts. A measurement or an answer from the supplier is necessary.

1. **2-layer via hole.** The page table gives 0.3 mm. The summary on the same page gives 0.15 mm. The capability page gives 0.15 mm.
2. **Via-in-pad on 2 layers.** The page says "Not Supported". The capability page and the via covering page (10 November 2026) give no layer limit. HyperRoute offers it for `jlcpcb_2l_standard`.
3. **Aspect ratio.** JLCPCB gives 8:1 as the best range, 10:1 as the usual limit, and 16:1 for HDI boards. PCBWay gives 8 for its standard class and 8 to 10 for the next class. The HyperRoute default of 8 agrees with the PCBWay standard class. A 0.15 mm hole in a 1.6 mm board has a ratio of 10.7.
4. **Via hole to track.** The capability page gives 0.20 mm. The JLCPCB HDI page (4 December 2026) gives 0.15 mm.
5. **Mask expansion on 2 layers.** The capability page gives 1:1. Two JLCPCB articles give 0.05 mm for each side on 1-2 layers.
6. **Component hole ring.** JLCPCB gives 0.18 mm (2 layers, 1 oz). PCBWay gives 10 mil (0.254 mm) as standard and 8 mil as advanced. OSH Park gives 5 mil.
7. **Text height.** JLCPCB gives 1.0 mm. PCBWay gives 0.8 mm, which is the HyperRoute default.
8. **Inner tracks.** IPC-2221 uses half the coefficient for inner tracks. The IPC-2152 data do not support this fixed factor. HyperRoute uses 0.85.
9. **Copper balance.** I found no primary source for a general limit in percent. This agrees with the text of item 269.

## 4. Proposed plan items

### A. Compare track width, spacing, via ring and edge distance with the profile on the board file

**Why.** `audit_board_fab_profile()` never reads `min_track_width_um` or `min_copper_spacing_um`. Only the Gerber path reads them (`src/fab_profile_audit.cpp:1890`, `:2158`). The report prints both limits, so a reader can think that the audit checked them. The verdict record says only that the original KiCad DRC is `unchecked`. A test board with 0.05 mm tracks, a 0.05 mm gap and a via ring of 0.025 mm gets `complete-clean` and exit code 0. The result is the same with a project file whose board rules are lower than the profile. With its default rules, KiCad 10.0.9 reports `track_width`, `clearance`, `annular_width` and `copper_edge_clearance` on this board. No open item covers this. Item 263 is about the source and the conditions of a value.

**Do.**
- In `audit_board_fab_profile()`, compare each segment and arc width with the profile. Compare copper of different nets with the profile spacing. Use the exact shapes that the verifier already has.
- Add `min_via_annular_ring_um`, `min_copper_to_routed_edge_um` and `min_copper_to_vcut_edge_um` to `FabCapabilityProfile`. Leave a value empty when the supplier gives none.
- Add the finding codes to `FabFindingCode` and the user guide. List each limit that the audit did not check in the JSON.

**Tests.** One board on each side of each limit, with and without a project file. A board with loose project rules. A Gerber export of the same board must give the same width and spacing result.

**Done when.** The test board gives four findings and no clean verdict. The 29 boards have recorded counts. The default routes do not change.

**Kill criterion.** If the spacing check adds more than 10% to the audit time on `video`, keep the width, ring and edge checks and give the spacing check its own option.

### B. Correct the JLCPCB and 2-layer profile values, and use the profile that the report names

**Why.** The profiles reject 245 vias on 6 boards that the capability page accepts. They accept 27 component holes on `complex_hierarchy` that the page rejects (ring below 0.18 mm). Without `--fab-profile`, `src/cli.cpp:2559` selects the multilayer limits, and `src/audit_report.cpp:1785` prints `jlcpcb_2l_standard`. A 2-layer board thus gets 0.09 mm limits below a 2-layer name.

**Do.**
- Set the values from the table "Each number that differs", with the source and the date that I read it. The files are `src/copperhead_parity.cpp:1348-1382` and `src/fab_profile_audit.cpp:58-79`.
- Put the values in one table. `src/cli.cpp:3230-3238` now joins two tables and drops the hole clearance.
- Select the profile one time, from the layer count, and give the same object to the audit and to the report.
- Keep the present, stricter via values as "preferred" values (item D), not as hard limits.

**Tests.** One test for each value of each profile. A 2-layer board without the option must show the same profile name and limits. Repeat the audit of the 8 boards in the evidence file.

**Done when.** The capability limits reject 0 of the 245 vias and report the 33 small rings. The profile name and the limits agree on all 29 boards.

**Kill criterion.** None for the name error, because it is a defect. If item 263 starts first, move the values into item 263 and close this item.

### C. Select the limits from the copper weight and the mask color of the board

**Why.** `fab_floor_for_copper_weight()` exists (`src/dru_rules.cpp:924`), but only tests set `copper_weight_oz`. No command uses it. A 2 oz board with 0.15 mm tracks gets `complete-clean`. JLCPCB needs 0.16 mm (2 layers), PCBWay gives 6/8 mil for inner layers, and Wuerth gives 275 um spacing for outer layers with 2 oz foil. The mask strip is also fixed at 0.10 mm, but JLCPCB needs 0.13 mm for black and white and 0.20 mm for 2 oz. Item 263 refuses a value whose conditions do not match. It does not select the correct value.

**Do.**
- Add rows for copper weight to each profile: track, spacing, component hole ring and mask strip. Do not interpolate between rows. A weight without a row gives `unknown`.
- Read the thickness of each copper layer from the stackup. Add `--copper-weight` for the boards without a stackup (10 of 29).
- Add a color field to `StackupMaskLayer` (`include/kr/kicad_pcb.hpp:99`) and read the mask color from the stackup. An unknown color gives the larger limit as a warning.
- Give the selected limits to the audit. Give them to the router only when the user selects a profile.

**Tests.** The same board at 1 oz and 2 oz, on each side of 0.16 mm. A mask strip of 0.11 mm with green and with black. A board with no stackup.

**Done when.** The 2 oz test board gives a finding for width, spacing and ring. A board without a stackup gives `unknown`, not a pass.

**Kill criterion.** If fewer than two suppliers publish the table as text, ship JLCPCB only and record the others as unknown.

### D. Separate "minimum" from "recommended" in each profile

**Why.** JLCPCB gives both values for some limits: component hole ring 0.18 and 0.25 mm (2 layers), 0.15 and 0.20 mm (multilayer), component hole to track 0.28 and 0.35 mm, via hole 0.15 and 0.20 mm. The audit has only one level. On the 29 boards, 153 component holes on 6 boards are below the recommended ring, and 33 are below the minimum. Eurocircuits also tells designers to keep a small margin above the class limits (4 June 2014). Old coupon data show that breakout falls quickly between 4 and 8 mil, but the data are too old for a present limit.

**Do.**
- Add an optional recommended value for each limit in `FabCapabilityProfile`. Fill it only when the supplier publishes one.
- Report a value between the two as `below_recommended`, with severity `warning`. It must not change the verdict.
- Add an option that makes the router use the recommended values first, and the minimum only for connections that stay open. Keep it off by default.

**Tests.** A ring at 0.17, 0.20 and 0.26 mm on a 2-layer board must give an error, a warning and no finding.

**Done when.** The report gives the count at each level for the 29 boards. A paired benchmark shows completion and via count with the router option on and off.

**Kill criterion.** If the router option loses one connection on the 29 boards, ship only the report.

### E. Include the track width tolerance in current and impedance results

**Why.** JLCPCB and PCBWay publish a width tolerance of 20%. With the HyperRoute current model, a track that is 20% narrow has a rise of 13.8 C, not 10 C. A track must be 1.25 times wider to keep the calculated width. `current_sizing` has a factor for copper thickness but none for width. The effect is smaller than the margin of the IPC-2152 envelope, so this item is the last one.

**Do.**
- Add an optional width tolerance to the profile and to `SizingConfig`. The default is 0, so present results do not change.
- Report the temperature rise and the impedance at the nominal width and at both limits of the tolerance.

**Tests.** Compare one inner and one outer track with a hand calculation. A tolerance of 0 must give the present bytes.

**Done when.** The audit gives three values for each sized net when the profile has a tolerance.

**Kill criterion.** If the supplier controls the impedance of the order, do not use the width tolerance for the impedance. If no user profile has a tolerance, close the item.

## 5. Not verified

- The text of IPC-6012, IPC-2221 and IPC-2222. I found only previews and secondary sources. The design formula for the pad and the ring values for Class 2 and Class 3 are thus not confirmed.
- The date of each change to the capability page. Only the laser imaging change of June 2025 has a date.
- Whether the capability page values for 2 layers apply to each order option and price.
- Whether KiCad stores the mask color in all board versions. I did not test this.
- The IPC-2152 comparison for each entry in the current table. I compared the table with the IPC-2221 formula and with the HyperRoute fit only.
- Defect rates for opens and shorts of present suppliers. I found no data.
- The Eurocircuits copper table and the Advanced Circuits values in the report. I did not open the original tables.
- Mask strips on the 29 boards. `scan_boards.py` uses pad rectangles, so I do not use its mask counts.
- The effect of items C, D and E on routing. I made no routing run.
