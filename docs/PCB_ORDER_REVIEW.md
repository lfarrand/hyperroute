# Checks before ordering a PCB

Michael W. published [14 things to ask your AI agent before you order the PCB](https://x.com/Michaelskywal/status/2136121216729510228) on 24 December 2026.
The supplied image ends during question 13. The full public article supplied the end of 13 and all of 14.
The author says neither board had been built. The examples below are reported design findings, without hardware validation.

This comparison uses HyperRoute `c1cbf41b`, the [plan](PLAN.md#4-the-items) and the work assigned to integration trains 13 and 14.
The links point to code and tests inspected for this review. The three new checks remain open.
The three additions are in [Phase BB](PLAN.md#phase-bb-2026-12-25-checks-before-ordering-a-board-items-397-to-399).

| # | Question in brief | What HyperRoute covers and what remains |
|---|---|---|
| 1 | Combine ICs? | [Permitted swaps](../src/swap_contract.cpp#L311) preserve a [permutation](../tests/test_swap_contract.cpp#L192) (125, 256). A [quad comparator](https://www.ti.com/product/LM339) illustrates the option. Electrical equivalence, shared failures, stock and price require a schematic and purchasing decision. Leave consolidation out. |
| 2 | Where to probe? | [Tool clearance](../src/tool_access_audit.cpp#L109) and [obstruction tests](../tests/test_tool_access_audit.cpp#L91) support planned access and insertion (264, 265, 345). Specify nearby returns for [low-inductance probing](https://download.tek.com/manual/TAP2500-TAP3500-TAP4000_User-077189600.pdf). Expected readings require a bring-up procedure. |
| 3 | First load, update and recovery? | [Variant selection](../src/assembly_variant.cpp#L338) and [vertical access](../tests/test_tool_access_audit.cpp#L56) (199, 201) cannot prove that one keyed plug fits or that a recovery control remains accessible. Add **397**. |
| 4 | Which parts to leave unfitted? | [Assembly variants](../src/assembly_variant.cpp#L338) and [DNP tests](../tests/test_assembly_variant.cpp#L229) cover declared fit choices (121, 163, 199, 200). [KiCad](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html) can exclude them from position files. Optional snubbers, values and safe combinations require circuit analysis. |
| 5 | Does the factory accept the files? | [Gerber audit](../src/fab_profile_audit.cpp#L2059) and [hole tests](../tests/test_fab_profile_audit.cpp#L467) cover parts of 147, 167, 190 and 329. Reuse 263, 331 and 373 for profile conditions and verdicts. The narrow bridge fault belongs to 392. See **399** below. |
| 6 | Which way does each part go? | [Polarity marks](../src/semantic_silkscreen.cpp#L1337), [polarized parts](../tests/test_semantic_silkscreen.cpp#L511) and [placement coordinates](../tests/test_pick_and_place_audit.cpp#L48) cover 197 and 200. Item 337 concerns legibility. Check the actual package and [assembler preview](https://jlcpcb.com/help/article/how-to-check-and-confirm-parts-placement-before-assembly) before accepting a rotation. |
| 7 | Which parts are close to an edge? | Separate [copper clearance](../src/fab_board_limits.cpp#L244) and [part spacing](../tests/test_placement_rules.cpp#L151) (329, 332) from panel edges and flex risk (268, 333, 334). [JLCPCB's 2.5 mm](https://jlcpcb.com/help/article/terms-and-conditions-of-jlcpcb-assembly-service) concerns component bodies. [Murata](https://article.murata.com/en-us/article/layout-helps-prevent-chip-mlcc-from-cracking) relates orientation to bending direction. |
| 8 | Reliefs or solid connections? | [Spoke capacity](../src/board_workflow_checks.cpp#L646) and [starved relief tests](../tests/test_power_planes.cpp#L1908) address 68 and 126. Use 266 for passive pad imbalance and 374 for rule support. [KiCad](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html) explains solderability. Avoid a blanket change to every pad. |
| 9 | How good is the decoupling? | [Pin assignment](../src/decoupling_placement.cpp#L342) and [missing capacitor tests](../tests/test_decoupling_placement.cpp#L188) complement 205, 328 and 380. Use 308, 343 and 376 for return paths, rail impedance and supply names. [Analog Devices](https://www.analog.com/en/resources/technical-articles/bypass-capacitor-and-coupling-capacitor-stabilizing-voltage-the-right-way.html) explains why placement alone is insufficient. |
| 10 | What can fasteners touch? | [Head clearance](../src/assembly_placement_audit.cpp#L338) and [via and copper tests](../tests/test_assembly_placement_audit.cpp#L428) cover 124. Use the actual [washer and head envelope](https://jlcpcb.com/blog/npth-design-guide) on each side with tolerance under 251, and 334 for flex. |
| 11 | What redundant copper remains? | [Loop detection](../src/board_audit.cpp#L3829) and [repair tests](../tests/test_board_audit.cpp#L1168) cover 6 and 71 in part. Use 276 and 321 for review, 361 and 395 for dangling tracks, 396 for estimated pours. [Duplicate geometry](https://docs.kicad.org/doxygen/classTRACKS__CLEANER.html) and an intentional parallel path need different treatment. Preserve review before deletion. |
| 12 | What needs an EMC review? | [Return paths](../src/board_audit.cpp#L1757) and [via tests](../tests/test_board_audit.cpp#L893) cover part of 71, 140, 193 and 196. Reuse 338, 341 and 367. [Plane continuity](https://www.ti.com/lit/wp/stda033/stda033.pdf?ts=1796843121059) is a layout check. [Cable filtering](https://www.murata.com/en-global/products/emc/emifil/library/knowhow/basic/chapter05-p1) needs interface and installation data. Emissions require measurement. |
| 13 | What changed in the rules? | The [review record](../tools/review_record.py#L171) and its [rules test](../tests/python/test_review_record.py#L288) describe one project. Item 277 stores a [human decision for one board](../tests/python/test_review_record.py#L761). Items 173, 277, 321, 351, 374 and 383 do not compare two rule sets or tie approval to each rule change. Add **398**. |
| 14 | What did the first reviewer miss? | The [input checks](../src/input_referee.cpp#L256) and [fault cases](../tests/test_input_referee.cpp#L331) cover geometry and preservation. Keep independent review and regression tests. Items 186, 198, 203, 204, 342, 379 and 388 cannot prove a mux is safe in every firmware state. Add **399** for the independently testable slot finding. |

## Evidence for the three additions

Sources checked on 24 and 25 December 2026. Recheck supplier conditions when implementing a profile.

**397.** The [Tag-Connect TC2030 drawing](https://www.tag-connect.com/wp-content/uploads/bsk-pdf-manager/2026/07/TC2030-Footprint.pdf)
shows alignment holes, latch clearance and bare contact pads. This is a six-contact example. The article describes ten pads.
[SEGGER's nine-pin connector](https://kb.segger.com/9-pin_JTAG/SWD_connector) gives a separate example of a voltage reference and signal roles.
[ST AN5673, section 3](https://www.st.com/resource/en/application_note/an5673-getting-started-with-stm32c0-mcu-hardware-development-stmicroelectronics.pdf)
shows why the device and boot settings matter. Keep the fixture, pin map and recovery instructions specific to the target.

**398.** The author reports clearance reduced from 0.20 to 0.15 mm on about 30 nets.
The [KiCad 10 PCB Editor manual](https://docs.kicad.org/10.0/en/pcbnew/pcbnew.html#custom-design-rules) explains reverse evaluation order.
Even an ignored rule may match before an earlier rule. Comparing rule names, file hashes or DRC counts alone misses the effect on nets.
The reason for a change and the designer's approval must come from the designer's record.

## Plated slots

**399.** The author reports eight short plated slots. HyperRoute already reads [tool centres and diameters](../src/gerber_reader.cpp#L2704)
and [tests G85 slot connectivity](../tests/test_gerber_reader.cpp#L179). A width check alone misses a short cut.
For a straight slot with round ends, a 0.50 mm tool moving 0.50 mm makes a 1.00 mm overall slot.

- The [JLCPCB ordering guide, section 4](https://jlcpcb.com/help/article/instructions-for-ordering) gives a general plated minimum width of 0.50 mm and overall length at least twice the width. Equality meets that rule.
- The [capability table](https://jlcpcb.com/capabilities/pcb-capabilities) lists 0.50 mm for two layers and 0.35 mm for multilayer, but the adjacent text repeats 0.50 mm. Use the agreed two-layer case for the test. Leave the multilayer width unassessed until confirmed. Unplated slots have a separate entry.
- The supplier's [design guidance of 21 July 2026](https://jlcpcb.com/blog/reliable-pcb-slot-holes-design) prefers a ratio of 2.5. Keep that preference separate from the ordering minimum of 2.
