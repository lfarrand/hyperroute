# EMA page on PCB layout guidelines: notes

- Page: <https://www.ema-eda.com/ema-resources/blog/pcb-design-layout-guidelines-best-practices-emd/>. The page gives two dates: published 3 February 2025 and updated 16 January 2025.
- HyperRoute source: commit `31745b34`. I read a copy of `src`, `include`, `tools` and `docs`.
- Research run: `trun_a9856c0370424028a93a63c48cda56a7` (processor `pro`, one run, no follow-up). The report is [REPORT.md](REPORT.md).
- My tests used the existing binary of the local build folder, built on 23 December 2026 at 07:09 UTC. I started no build and no routing run. I ran only placement (`--place-only`) and the audit on small boards.

The page is general. It has no numeric limit. It names only IPC-2221 as a source for a value.
Its links to OrCAD and Allegro are more useful than its text. They show which steps the commercial tool checks.

## 1. Advice list

### 1.1 Advice on the page

| # | Advice (no numbers on the page) | HyperRoute today | Result |
|---|---|---|---|
| 1 | Start the layout from a reviewed schematic | Items 104 and 198: pre-flight check (`src/preflight.cpp:37`) and schematic parity | covered |
| 2 | Set the design rules before the layout | Reads `.kicad_pro` and `.kicad_dru`. Item 187 finds patterns that match no net. The placer ignores the KiCad rules for placement, and no native report says so. | **gap** (proposals 1 and 3) |
| 3 | Calculate the track width from current, temperature rise and copper thickness (IPC-2221) | `src/current_sizing.cpp` uses IPC-2152, the newer standard | covered |
| 4 | Select via sizes for the current, the heat and the supplier | `required_via_count()` (`src/current_sizing.cpp:1099`), `include/kr/via_current.hpp`, `below_min_via_drill` (`src/fab_profile_audit.cpp:38`), items 190 and 306 | covered |
| 5 | Keep space between components for soldering, inspection and repair | One courtyard gap of 250 um for all pairs (`include/kr/placer.hpp:162`). No gap for each package pair. | **gap** (proposal 1, and section 4.4) |
| 6 | Use ground and power planes to control impedance | `--auto-planes`, the impedance solver of item 71, and `si.impedance-deviation` | covered |
| 7 | Use a symmetrical stackup against warp | Item 269 compares the copper of opposite layers. It does not compare the dielectric thickness of opposite layers. | planned (item 269) |
| 8 | Put a ground plane next to each signal layer | `no_reference_copper`, `plane_void` and `plane_net_split` (`src/board_audit.cpp:43`, `:1126`). The check looks at the real copper next to each track. | covered |
| 9 | Keep hot parts away from sensitive parts | `include/kr/thermal_placement.hpp:46` (`ThermalPartSpec` with a temperature limit) and item 48 | covered |
| 10 | Use large copper areas or heatsinks | Items 17, 68, 156 and 169 | covered |
| 11 | Use controlled impedance for DDR, USB, HDMI and Ethernet | Items 57, 60, 69 and 71 | covered |
| 12 | Use direct signal paths | Items 120, 138 and 139 | covered |
| 13 | Do not use right-angle turns | `acute_acid_trap` (`src/board_audit.cpp:52`), corner counts in item 138, 45-degree clean-up | covered. See section 3 for the electrical reason. |
| 14 | Put shields round sensitive analog areas | No shield can or guard ring function. The page gives no limit or method. | not applicable without a limit |
| 15 | Put parts in groups by function | Item 47 (`src/region_infer.cpp`), item 301 | covered |
| 16 | Keep analog and digital groups apart | `src/region_infer.cpp:3283` uses 5 mm or 8 mm | covered. The values have no source. |
| 17 | Put processors and oscillators near their supply | Net weights of item 47, and item 300 | planned (item 300) |
| 18 | Put decoupling capacitors at the supply pins | Item 328 | planned (item 328) |
| 19 | Use wide tracks or vias direct to the plane for these capacitors | Item 205 reserves both paths. Item 328 adds the ground pad distance. | planned (item 328) |
| 20 | Use several capacitor values in parallel | A circuit decision | not applicable. See section 3. |
| 21 | Put the supply parts near the power input, with a low-resistance path to each IC | Items 49, 117 and 188 calculate the voltage at each pin | covered |
| 22 | Do not put components near the board edge | The placer uses the copper edge clearance plus 0.1 mm (`src/place_route_loop.cpp:2379`). It does not read a KiCad edge rule for parts. | **gap** (proposal 1). Item 268 covers the panel part. |
| 23 | Obey the spacing of the pick-and-place machine | See row 5 | **gap** (section 4.4) |
| 24 | Use few layers, but keep width, spacing and signal quality | The user selects the layers. Item 271 reports the price class. | planned (item 271) |
| 25 | Keep high-power and low-power planes apart | `--plane`, split planes, `split_pour_bridge`, and item 252 for overlap | covered |
| 26 | Give sensitive analog circuits an isolated ground plane | The audit reports a track that crosses a gap. The router does not make a split by itself. | covered. See section 3. |
| 27 | Use several vias in a grid for high current | `src/power_stage_pours.cpp:1891` and item 306 | covered |
| 28 | Use thermal relief on vias | `src/power_planes.cpp:2668` checks the spoke current of a pad. KiCad connects a via solid to its zone. | not applicable. The advice is wrong for most vias. See section 3. |
| 29 | Keep components accessible for automatic assembly and inspection | Items 124 and 201 | covered in part. See row 5. |
| 30 | Give clear silkscreen labels | `src/semantic_silkscreen.cpp:20`, `silkscreen_hazard`, minimum text height in `include/kr/board_audit.hpp:417` | covered |
| 31 | Add test points for in-circuit test, and keep them accessible | Items 264 and 265 | planned (items 264 and 265) |
| 32 | Use boundary scan (JTAG) for complex ICs | A circuit decision | not applicable |
| 33 | Verify the layout before release, with a real-time design rule check | The stage gate, `--audit-board`, KiCad DRC in the harness, and item 270 for the release files | covered |

### 1.2 Checks in the commercial tool

"Cadence" is one of two sources. DFM is the [OrCAD X DesignTrue DFM Rules Guide](https://create.goengineer.com/hubfs/gated_content/cadence-orcad-x-dfm-rules-guide.pdf) v23.1.
EC is the [Cadence text on electrical constraints](https://community.cadence.com/cadence_technology_forums/pcb-design/f/allegro-x-pcb-editor/58367/understanding-electrical-constraints-in-allegro-pcb-editor).

| Automatic check in the commercial tool | KiCad 10 | HyperRoute | Result |
|---|---|---|---|
| Gap for each package pair, with four values for side and end (`DFA_PKG_TO_PKG_SPACING`, DFM) | `courtyard_clearance` with a condition, but no side or end | One value for all pairs | **gap** |
| Component body to outline and to cutout (`DFA_COMP_TO_OLN`, DFM) | `physical_clearance` to `Edge.Cuts` | Copper margin only | **gap** |
| Maximum parallel length for a gap, for each net (`Max Parallel`, EC) | No rule | Only inside a differential pair | **gap** |
| Maximum crosstalk from all nets and from one net (EC) | No check | `deferred_extension` (`src/diff_pair_inspector.cpp:1663`) | gap, but it needs a field model. Not proposed now. |
| Return path, with reference nets and layers and an ignored length (EC) | No check | Items 71 and 140 | covered |
| Impedance target and tolerance (EC) | No check on routed tracks | Item 71 | covered |
| Maximum via count for each net (EC) | `via_count` | No use of the KiCad rule. The rule name is not in `src`. | **gap** (proposal 3 reports it) |
| Stub length (EC) | No rule for a branch | Items 141 and 189 | covered |
| Series parts inside one net (xNet) | Not in the KiCad 10 manual | `discover_series_links()` (`src/length_match.cpp:521`) | covered |
| Maximum exposed length on an outer layer (EC) | No rule | No check | Small gap. Not proposed, because I found no limit with a source. |
| Test point to outline, cutout, silkscreen, test point and component (`DFT_*`, DFM) | No equal check | Item 264 | planned |
| Solder paste to outline, via and other paste, and missing paste (DFM) | Not in the list of rule types | No check | Small gap. The footprint library controls it. Not proposed. |
| Acid trap by angle and by area (DFM) | `track_angle` for tracks only | `acute_acid_trap` by angle | covered |

The EMA page for [Allegro X AI](https://www.ema-eda.com/ema-resources/product-guide/x-ai/setup-recommended-inputs) is the most useful related page.
It tells the user to define the package-pair gaps **before** the automatic placement, because the placer reads them.
It also permits more space round a BGA, a connector and a test point. It gives 25 mil (0.64 mm) between an IC and a discrete part as acceptable.
It warns that a larger value can move the decoupling capacitors away from the IC.

## 2. Source check

| Claim | Result |
|---|---|
| Cadence checks package pairs with four values for the orientation | **Confirmed** in the DFM guide. The example `10:12:20:21` is a format example and not a recommendation. |
| The DFM guide has a check for the number of thermal connections (report, table 1) | **Not confirmed.** The text that I extracted has only a check for negative plane islands near thermal reliefs. |
| `Max Parallel` has up to four pairs of length and gap | **Confirmed** in a [Parallel Systems note](https://www.parallel-systems.co.uk/images/PDF/Constraint_modes.pdf) of 2016 and in a [Cadence forum thread](https://community.cadence.com/cadence_technology_forums/pcb-design/f/pcb-design/14389/help-how-the-parallelism-command-works-on-constraint-manager-allegro-16-2/1248824). The tool adds the lengths in each gap class. The thread is for version 16.2. |
| KiCad 10 has `courtyard_clearance`, `physical_clearance`, `via_count` and component classes | **Confirmed** in the [KiCad 10.0 manual](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html). The list of rule types has no parallel length and no crosstalk. |
| The example of KiCad for the distance from a part to the edge works | **Wrong in my test.** The example uses the layer name `F.Courtyard`. KiCad 10.0.9 gave 0 findings with it at 8 mm. The name `F.CrtYd` gave 142 findings on the same board. |
| Near-end crosstalk is 1.9% at a gap of 2 widths and 1.0% at 3 widths (microstrip) | **Confirmed** in Bogatin, second edition, figure 10-27. Stripline gives 0.57% at 3 widths. The values apply to 50 ohm lines in FR-4. |
| Crosstalk is 58, 35 and 22 mV at 1, 2 and 3 widths | **Confirmed** in [ACM 3508297.3508315](https://dl.acm.org/doi/fullHtml/10.1145/3508297.3508315). It is a simulation with 4 mil tracks, 2,000 mil length and 0.3 ns rise time. I did not find the source amplitude. |
| Near-end crosstalk increases with length up to a saturation length | **Confirmed** in the [Signal Integrity Journal](https://www.signalintegrityjournal.com/articles/2722-coupled-transmission-lines-and-crosstalk). The example is 295 mil at 0.1 ns. |
| Murata asks for 10 mm or more from an edge, a screw hole and a connector | **Confirmed** as an example value in a [Murata article](https://article.murata.com/en-global/article/strain-crack-mechanism-and-preventive-measures-for-mlcc) of 28 August 2012. The part must be parallel to the separation line. |
| Other vendors give a distance for ceramic capacitors | **Confirmed for one vendor.** Knowles says that the stress zone is typically within 5 mm of the edge or a fixing point. TDK and Samsung give the direction but no distance. |
| Failure of 1206 capacitors is 0.01% at 1.84 mm and 10% at 2.56 mm of board deflection | **Confirmed** in the NASA review, which cites KEMET. It is a bend test. It does not give an edge distance. |
| IPC-2221 asks for thermal relief only on holes that are soldered | **Confirmed** in section 9.1.3 of the 1998 edition: "only required for holes that are subject to soldering in large conductor areas". I did not read the present edition. |
| Thermal vias must have no thermal relief | **Confirmed** in the MPS guide for motor drivers. |
| IPC-2221 limits bow and twist to 0.75% with surface mount parts and to 1.5% for other boards | **Confirmed** in the 1998 edition. The report found no limit for copper imbalance. |
| Equal vias share the current approximately equally | **Confirmed as the view of one author**, from a model with 9 vias and similar cases. It is not a general rule. |
| Bittele and JLCPCB publish a table of package gaps | **Confirmed.** The tables do not agree. See section 3. |

### Tests on HyperRoute

I put one rule at a time next to the held-out board `mavbridge` (38 parts) and ran `--place all --place-only`.
I selected the rule values for the test. They are not rules of that project. The designer's input also breaks them (24 and 73 findings).

| Rule file | Placed board | Verdict of the placer | KiCad 10.0.9 findings for that rule |
|---|---|---|---|
| None | `909ead393149` | `ok=true`, 38 of 38 placed | 0 |
| `courtyard_clearance` minimum 1 mm | `909ead393149` (same bytes) | `ok=true`, 0 violations | 30, with gaps of 0.26 to 0.96 mm |
| `physical_clearance` minimum 3 mm from `F.CrtYd` to `Edge.Cuts` | `909ead393149` (same bytes) | `ok=true`, 38 of 38 placed | 44, on 9 parts |

- Three more small boards gave the same bytes with and without a rule. A condition with `hasComponentClass()` also had no effect.
- The placement report and `--audit-board` did not mention the ignored rule. The `rule_coverage` part of the audit had no diagnostic.
- The evidence is in `work/dru_test2.sh`, `work/dru_test3.sh`, `work/phys3.sh`, and `work/d.json` for the 1 mm rule.

### Measurement of parallel runs

`work/measure.py` reads the designer's copper of 11 KiCad demo boards. It adds the length for each pair of signal nets on one layer where the edge gap is less than 2 track widths.
It omits power nets by name, nets with a zone, the two nets of a pair and segments shorter than 0.5 mm. A control board with a known answer (30 mm) passed.

| Board | Pairs of 10 mm or more | 25 mm or more | 50 mm or more | Longest |
|---|---|---|---|---|
| `video` | 207 | 126 | 67 | 284 mm |
| `kit-dev-coldfire` | 76 | 43 | 15 | 114 mm |
| `tinytapeout-demo` | 54 | 18 | 2 | 71 mm |
| `interf_u` | 50 | 27 | 4 | 58 mm |
| `multichannel_mixer` | 8 | 4 | 0 | 26 mm |
| `One-Air-Max` | 8 | 4 | 1 | 96 mm |
| Five other boards | 0 | 0 | 0 | 10 mm or less |

This shows that long runs are frequent on designer boards. It does not show that these boards have a problem.
Thus a fixed "3W" error is not useful, but a sorted list is.

## 3. Conflicts

I do not select a side. Each conflict needs a measurement or a user value.

| Advice | Contradiction |
|---|---|
| Use thermal relief on vias | IPC-2221 (1998) asks for it only on soldered holes. MPS says that thermal vias must never have it. |
| Isolate the analog ground plane | TI ([slyt512](https://www.ti.com/lit/an/slyt512/slyt512.pdf)) shows that a track across a split makes a large return loop. |
| Do not use right-angle turns, because of EMI | A paper by Montrose finds no measurable reflection from 90-degree corners with a 3 GHz analyzer. It calculates 0.014 pF for a 0.18 mm track. |
| Use several capacitor values in parallel | A Clemson paper of 2002 measured 1 nF with 82 pF. Above resonance, two equal 1 nF capacitors decreased the coupling by 6 dB. The unequal pair did the same above 400 MHz, but it also had a resonance peak between the two values. The paper prefers equal capacitors for this reason. The report also cites TI against mixed values. I did not check the TI text. |
| Gap between a 0402 part and a BGA | JLCPCB: 1.0 mm. Bittele: 125 mil (3.18 mm). |
| Gap between a 0402 part and an SOIC | JLCPCB: 0.4 mm. Bittele: 40 mil (1.02 mm). |
| Space round an IC | More space helps assembly and repair. EMA warns that it makes the decoupling worse. This is a conflict with item 328. |
| Distance of a ceramic capacitor from the edge | Murata: 10 mm or more as an example. Knowles: 5 mm stress zone. Bittele: 3.18 mm for all parts on the top side. |
| Gap between signals | Bogatin: 2 widths is acceptable for noise. TI ([spraar7](https://www.ti.com/lit/an/spraar7j/spraar7j.pdf)): 5 widths between high-speed pairs. |

## 4. Proposed plan items

The first item has the best evidence. Proposals 1 and 3 can be one item if you prefer a small number of items.

### 4.1 Obey the KiCad rules for part gap, board edge and component class in the placer

**Why.** A KiCad project can state how far parts must be from each other and from the edge. HyperRoute ignores these rules and gives `ok=true`.
In my test the placed board had the same bytes with and without the rules. KiCad then found 30 and 44 errors (section 2).
The words `courtyard_clearance` and `physical_clearance` occur only in a list of known names (`src/cross_format.cpp:423`). No code in `src` reads a component class.

The commercial placer reads the same information before it starts. The `pcbcart` research also proposes to read `courtyard_clearance` (its proposal 1). Combine the two items.

**Do.**
- Read `courtyard_clearance` in `src/dru_rules.cpp`, and `physical_clearance` when one side is a courtyard and the other side is `Edge.Cuts`.
- Read the component classes of each footprint in `src/kicad_pcb.cpp`. Add `hasComponentClass()` to the rule conditions (`src/dru_rules.cpp:1644` now reports an unsupported function).
- Give `PlacerBoard` a gap for each pair of parts and an edge distance for each part. Fill them in `build_placer_board_from_placement()` (`src/place_route_loop.cpp:894`).
- Use them in the legalizer (`src/placer.cpp:1592` and `:1663`), in the final check (`:3464` and `:3571`), in `src/thermal_placement.cpp` and in `src/channel_arrays.cpp`.
- Report each pair and each part that breaks a rule, with the rule name, the distance and the limit. Add the same check to `--audit-board`.
- If two locked parts break a rule, report it and do not move them.
- Keep the present margin when the project has no such rule. Add no new default value.

**Tests.** A pair at each side of the limit. A rule for one class pair only. Two rules where the later rule wins. A negative courtyard gap. A part near a straight edge, a curved edge and a cutout.

The layer names `F.CrtYd` and `F.Courtyard`: do what KiCad 10.0.9 does, and warn when a name matches no layer.
Without a rule, the placement is byte-identical to `main`. The result is the same at one and four threads.

**Done when.** Use `mavbridge` with each of the two rules of section 2. KiCad 10.0.9 finds no error for that rule, or the report names the part and the reason.
On the eight demos without such rules, all placements are byte-identical to `main`.

**Kill criterion.** The placer cannot find a legal place for all parts on two or more of the test boards.
In that case, keep the check and the report. Make the rule a cost and not a limit.

### 4.2 Report long parallel runs between separate nets

**Why.** Allegro has a rule for the maximum parallel length at a gap. KiCad 10 has no equal rule. HyperRoute checks coupling only inside a differential pair, and its crosstalk check has the status `deferred_extension`.
Item 142 lists this as an expected gap. Its open [PR #324](https://github.com/lfarrand/hyperroute/pull/324) confirms the gap (row 7) but adds no check. No other plan item covers it.

Six of 11 demo boards have runs of 25 mm or more at a gap below 2 widths: 222 net pairs in total.
In a published simulation, a change of the gap from 1 to 3 widths decreased the crosstalk from 58 to 22 mV.

**Do.**
- Add a read-only audit `src/parallel_run_audit.cpp` and call it from `audit_board()`.
- For each net pair, add the overlap length in each gap class on the same layer. Join the segments of one net first, so that a divided track does not change the result.
- Also find overlap on adjacent signal layers that have no reference copper between them. Use the copper test that `no_reference_copper` uses.
- Let the user give up to four pairs of length and gap for each net class, as `Max Parallel` does. Without limits, the report is a sorted list with no pass or fail.
- Show the gap in track widths and in dielectric heights. If the stackup is missing, write `unknown` for the second value.
- If the user gives a rise time, show the length as a part of the saturation length. Cite the formula and its limits. Give no voltage.
- Omit the two nets of a declared pair. Report nets inside a declared bus in a separate group.
- Do not change the router in this item. A later item can add a cost if the list helps.

**Tests.** Two straight tracks at each side of a gap limit. One track in ten parts must equal one track in one part. A 45-degree run, an arc, a run on adjacent layers with and without a plane, a differential pair and a missing stackup.

The order of the input must not change the report. The control case of `work/measure.py` must give 30 mm.

**Done when.** The report gives the list for the 29 boards, for the designer's copper and for the routed copper. The longest runs on `video` and `kit-dev-coldfire` agree with a manual measurement in KiCad.
The added time is below 5% of the audit time. The 5% is a proposal and has no source.

**Kill criterion.** Calculate the crosstalk of 20 listed pairs with a coupled-line field solver. If the order of the list does not agree with the order of the calculated values (rank correlation below 0.7), keep the item as an option only. The 0.7 is a proposal and has no source.

### 4.3 List the custom rules that a native job did not apply

**Why.** The plugin lists the rules that it cannot give to the router. The native path does not.
The audit of `mavbridge` with a rule that HyperRoute ignores gave an empty `rule_coverage` part. A user can think that the rule passed.

KiCad 10 documents 34 rule types. I searched `src` for 29 of them. Nine names do not occur as a quoted name in any source file:
`assertion`, `bridged_mask`, `connection_width`, `hole_size`, `physical_hole_clearance`, `track_angle`, `track_segment_length`, `via_count` and `zone_connection`.
`detect_unsupported_kicad_dru_constraints()` (`src/cross_format.cpp:416`) accepts a rule type when it knows the name, even if no code applies it. Only the cross-format report calls it.

**Do.**
- Make one table with each KiCad 10 rule type and the stages that apply it: placement, routing, audit or none.
- Extend `src/rule_coverage.cpp`. For each rule in the `.kicad_dru` file, report the stages that applied it and the stages that ignored it.
- Write a warning in the placement report, the routing report and the audit when a rule had no effect. Give the rule name and the line.
- Replace the list in `src/cross_format.cpp` with the same table.
- Do not make the warning an error by default. Add an option that stops the job.

**Tests.** One rule file with each of the 34 types. A test that fails when a type is in the KiCad manual list but not in the table. A rule with a condition that cannot be read. A file without rules gives the same report as before.

**Done when.** Each of the 34 types gives a line in the report. The three rule files of section 2 give a warning, or a check after proposal 4.1 is complete.

**Kill criterion.** None for the report. If the warning occurs on more than half of the 29 boards for silkscreen and text rules only, put those types in one summary line.

### 4.4 Gaps that the `pcbcart` research already proposes

I found the same two gaps independently. I do not propose them again. Add this evidence to those items.

- **Gap for each package pair (its proposal 2).** The commercial tool uses this table as an input to the automatic placement.
  The table has separate values for the side and the end of a part.
  The JLCPCB and Bittele values differ by a factor of three for a chip part next to a BGA. A default for all users is thus not possible.

- **Ceramic capacitors near a break line (its proposal 3).** Knowles gives a second distance: 5 mm from an edge or a fixing point.
  On my 11 boards, 57 surface mount capacitors have a pad center within 5 mm of the edge. 14 of these are more than 45 degrees from parallel.
  On `StickHub`, 8 capacitors are within 2 mm and all 8 are parallel. Thus some designers use the direction and not the distance.

Add one line to item 269: also compare the dielectric thickness of opposite layers, because IPC-2221 asks for a symmetrical construction.

## 5. Not verified

- I did not use Allegro or OrCAD. The behavior of these tools comes from their documents, from resellers and from a forum.
- I did not find which license level contains each electrical check. The assembly checks in the DFM guide are in the "Core" part.
- I did not read the present editions of IPC-2221, IPC-2152, IPC-6012 or IPC-7352. The IPC-2221 text is from 1998.
- The crosstalk values come from a book and a simulation. I found no formula with a stated error that applies to microstrip and to stripline.
- I found no limit with a source for copper imbalance, for exposed length on outer layers, or for spoke width as a function of current.
- The native routing report was not tested with an ignored rule, because the brief does not permit a routing run. Proposal 4.3 uses the placement report, the audit and a text search for that part.
- I tested the ignored rules on four small boards. A fifth board (`tepmachcha`) had no legal placement with or without a rule.
- I ran the placement tests without the `.kicad_pro` file of the board. KiCad also reported pads 0.40 mm from the edge against its default of 0.50 mm. I did not find the cause. It can come from the missing file.
- The net filter in `work/measure.py` uses names. It can omit a signal net or include a power net. `complex_hierarchy` had no signal net after the filter, so its zero has no meaning.
- The research report says that many of its URLs are missing for single statements. I used only claims that I opened myself, and section 2 lists them. I did not check its statements on MT-031, CompuPhase, SynQor limits, Eurocircuits or the NIST crosstalk paper.
