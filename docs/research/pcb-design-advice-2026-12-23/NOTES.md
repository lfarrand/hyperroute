# PCB design advice against HyperRoute: notes, 2026-12-23

**Question.** What do PCB design guides and experienced designers advise that HyperRoute cannot do today?

**Sources.** Nine PDF documents, four web pages and ten designer comments. The comments came with the request and have no public link.
**HyperRoute.** Commit `31745b34`, which is `main` at `30abf17c` with the item 203 test board and item 328.
**Result.** 23 new plan items (329 to 351) in Phase AT. Most of the advice is already covered. The table in section 2 shows where.

A document gives advice, not proof. Each item states its evidence, and most new checks report a value and do not change a route.

## 1. Sources

| Source | Date | Use |
|---|---|---|
| Würth Elektronik, *BASIC Design Rules*, version 2.0 | April 2023 | Limits by copper weight, drill, mask and edge |
| KYOCERA AVX, *Parasitic Inductance of Multilayer Ceramic Capacitors* | no date in the text | Inductance by package |
| Altium, collection of PCB design guidelines | no date in the text | General layout advice |
| Texas Instruments, *High Speed Layout Guidelines* (SCAA082A) | 2017 | Crosstalk, return path, vias, decoupling |
| Texas Instruments, *PCB Design Guidelines for Reduced EMI* (SZZA009) | 1999 | Grounding, oscillator, zones |
| David L. Jones, *PCB Design Tutorial*, revision A | 2004 | General practice. Two of the files were identical |
| Sierra Circuits, *High-Speed PCB Design Guide* | 2020 | Spacing, reference planes, decoupling, placement |
| EMA Design Automation, *The Hitchhiker's Guide to PCB Design* | 2018 | Test access, assembly, documentation |
| Analog Devices, *Basic Linear Design*, chapter 12 | 2007 | Grounding, partition, leakage |
| [PCBCart, rules of PCB design](https://www.pcbcart.com/article/content/rules-of-PCB-design.html) | read 23 December 2026 | [Notes](pcbcart/NOTES.md), [report](pcbcart/REPORT.md) |
| [Placement diagrams](https://cushychicken.github.io/placement-diagrams/) | read 23 December 2026 | [Notes](placement-diagrams/NOTES.md), [report](placement-diagrams/REPORT.md) |
| [JLCPCB, design rules and best practices](https://jlcpcb.com/blog/pcb-design-rules-best-practices) | read 23 December 2026 | [Notes](jlcpcb/NOTES.md), [report](jlcpcb/REPORT.md) |
| [EMA, layout guidelines for EMI](https://www.ema-eda.com/ema-resources/blog/pcb-design-layout-guidelines-best-practices-emd/) | read 23 December 2026 | [Notes](ema-eda/NOTES.md), [report](ema-eda/REPORT.md) |

The PDF files and the page copies are not in this repository, because other people own the text.
The four reports come from the Parallel CLI, as received. Each `NOTES.md` states what was checked in the source.

## 2. Coverage

"Covered" means that a completed item does this. "Planned" means that an open item already had it before this review.

| Advice | HyperRoute | Items |
|---|---|---|
| Set rules from the board maker, and check them often | Covered for drill, mask and Gerber. The board audit does not check width and spacing, and no report names an ignored rule | 158, 187, 190, **329**, **330**, **351** |
| Use other limits for heavy copper and for a mask color | Gap | 263, **331** |
| Prefer the recommended limit to the minimum | Gap | **331** |
| Place connectors, holes and mechanical parts first | Covered | 46, 103 |
| Make a placement diagram before the layout | Blocks are covered. The rule check, the KiCad areas, the editable file and the pin groups are gaps | 47, 175, 302, **346**, **347**, **348**, **349**, **350** |
| Keep parts apart, and more for some package types | A fixed 0.25 mm gap. The placer ignores the KiCad gap and edge rules | 46, **332**, **333** |
| Separate analog, digital, power and radio areas | Covered in placement, without a source for the distances | 47, **335** |
| Put decoupling capacitors at the supply pins | Planned | 328 |
| Put crystals, protection parts and terminations at their pins | Gap | **336** |
| Select the number and the value of decoupling capacitors | Gap in analysis | **343** |
| Rate capacitors at two times the voltage, and check each rating | IC pins only | 204, **342** |
| Keep ceramic capacitors away from edges and screws, and turn them | Gap | 124, **334** |
| Check the height of parts and the fit in the case | Gap for heights. The full case check stays in mechanical CAD | **345** |
| Do not run signals in parallel, on one layer or on adjacent layers | Gap | **338**, **339** |
| Keep fast signals away from plane edges and from other regions | Gap | **341** |
| Do not cross a gap in the reference plane, and add return vias | Covered | 71, 140, 191 |
| Make via stubs short | The audit uses a mean layer height | 66, **340** |
| Match lengths, and route pairs together | Covered | 57, 58, 60, 69, 189 |
| Give power tracks a width from the current | Covered | 44, 49, 118 |
| Use planes, pours, thermal reliefs and stitching vias | Covered | 68, 115, 116 |
| Join separate grounds at one point | Gap in the check | **344** |
| Make the loops of a switching supply small | Covered | 193, 196 |
| Separate the sense track from the power track | Covered | 188, 194 |
| Keep high voltage apart, with creepage and clearance | Covered | 246 |
| Round corners and pours at 5 kV to 10 kV | Planned for tracks | 243 |
| Add test points, and keep access to each net | Planned | 264, 265 |
| Reserve panel edges and fiducials | Planned | 268 |
| Balance the copper between layers | Planned | 269 |
| Avoid tombstoning with equal heat at both pads | Planned | 266 |
| Report features that cost more | Planned | 271 |
| Make designators readable, and mark polarity | Polarity is covered. Text position after placement is a gap | 197, **337** |
| Use the parts list and the assembly variant | Covered | 199, 200 |
| Route the difficult signals first, and by hand if necessary | Covered by kept copper and routing plans | 72 |

## 3. Local measurements

These are counts on public demo boards, not error rates. The board files are the originals, with no new routing.

| Measurement | Result |
|---|---|
| Net pairs on one layer, parallel for 10 mm or more, gap below 2 track widths | `video` 206 (longest 283.6 mm), `kit-dev-coldfire-xilinx_5213` 77 (113.6 mm), `tinytapeout` 59, `interf_u` 52, `One-Air-Max` 7 |
| Net pairs on adjacent copper layers, overlap for 5 mm or more | `video` 27 (longest 227.3 mm) |
| Ceramic capacitors of size 1206 or larger on `video` | 69, of which 8 are within 5 mm of the edge |

The counts include buses. For the adjacent layers, the script did not look for a plane between them.

Full placement (`--place all --place-only`), three seeds:

| Board | Value | Original | Seed 1 | Seed 2 | Seed 3 |
|---|---|---|---|---|---|
| `kit-dev-coldfire-xilinx_5213` (160 of 160 placed) | Distance from the 8 MHz crystal to its IC pins, mm | 23.3 | 62.0 | 27.1 | 40.5 |
| same | Designators with their center in a courtyard, of 160 | 6 | 82 | 92 | 83 |
| `RoyalBlue54L-Feather` (result not legal) | Distance of crystals Y2 and Y1, mm | 3.3 and 5.4 | 7.9 and 8.6 | not run | not run |

KiCad gap rule, tested with `--place all --place-only` and `(constraint courtyard_clearance (min 1mm))`:

| Board | Placed file with and without the rule | Verdict of the placer | KiCad 10.0.9 errors for the rule |
|---|---|---|---|
| `pic_programmer` | same bytes | `ok=true`, 63 of 63 | 79 |
| `multichannel_mixer` | same bytes | `ok=true`, 114 of 114 | 119 |

The [EMA notes](ema-eda/NOTES.md) made this test first on `mavbridge`, which is in the held-out corpus. We repeated it on public demo boards.
The items name only the demo boards, because a held-out board must not become a target.

We have no parallel-run measurement on copper that HyperRoute routed. Item 338 asks for it.

## 4. Where the sources disagree

| Subject | Opinions | What the plan does |
|---|---|---|
| 90-degree corners | Some comments and guides forbid them. Others say that they matter only for controlled impedance | No new rule |
| Decoupling values | Several values in parallel (TI, Sierra Circuits), or one large value in a small package, with less capacitance under DC voltage | Item 343 calculates the actual board |
| Ground | One solid plane, or separate grounds that join at one point | The designer decides. Item 344 checks the decision |
| Track spacing for crosstalk | 2 to 3 widths (TI), 5 widths between pairs and 1.27 mm for clocks (Sierra Circuits) | Item 338 reports the values. The user gives the limit |
| Gap between parts | Two 0402 parts differ by a factor of about seven between suppliers | Item 333 uses one named assembler |
| Capacitor at the pin or a gap round a QFN | Near the pin (all guides), or 1.0 mm from a QFN (JLCPCB) | Item 328 has priority, and item 333 reports the conflict |
| Placement grid | A grid for tidy placement, or no grid | Item 332 makes it an option |
| Fewer crossings | The diagram page uses them as a guide. No source shows fewer vias on routed boards | Item 350 is a trial with weight 0 |
| Autorouters | One comment says that a router does not correct a bad placement | We agree. Most of the items concern placement and checks |
| Thermal relief on vias | The EMA page asks for it. IPC-2221 (1998) asks for it only on soldered holes, and MPS forbids it for thermal vias | No change |
| Ceramic capacitor to edge | 10 mm (Murata example), 5 mm (Knowles) or 3.18 mm for all parts (Bittele) | Item 334 makes it an option |

## 5. Left out on purpose

- **Schematic matters.** Connector ground pins, second sources, microcontroller pins, fuses, soft start and part choice. HyperRoute reads a netlist and does not design a circuit.
- **Work of people.** Design reviews, prototype runs, notes about hardware changes, thermal cameras, part libraries and data sheet folders.
- **Guard rings for very high impedance nodes.** Only the Analog Devices chapter asks for them. A user can draw one, and the router keeps it.
- **Tolerance of the track width in current and impedance results.** The effect is small in comparison with the other limits. See proposal E of the [JLCPCB notes](jlcpcb/NOTES.md).
- **Renumber the designators.** KiCad has this function, and a change to the schematic is not the work of a router.
- **Shield cans, exposed length on outer layers and solder paste gaps.** The EMA notes found no limit with a source.
- **Ground grids, wave solder direction and jumpers that a person can cut.** They apply to few new boards.
- **Values for open items.** Items 263, 264 and 269 now refer to section 6. They need no new item.

## 6. Values for open items

**Item 263, process profiles.** Würth Elektronik BASIC, April 2023. Read the original before use, because these values have conditions.

| Value | Limit |
|---|---|
| Drill depth to diameter | 8:1 maximum |
| Hole to hole | 0.30 mm, or 0.50 mm by hole type |
| Copper to a routed edge | 0.23 mm |
| Copper to a V-cut | 0.45 mm |
| Mask web | 70 µm |
| Silkscreen clearance and line width | 0.30 mm and 0.15 mm |
| Plugged via hole to a solder pad | 0.40 mm |
| Outer spacing for foils of 1/2, 1, 2 and 3 oz | 120, 180, 275 and 390 µm |

**Item 269, layer symmetry.** Also compare the dielectric thickness of opposite layers. IPC-2221 (1998) asks for a symmetrical construction.

**Item 264, test access.** EMA guide, 2018: test pads of 0.89 mm or larger, a pitch of 2.54 mm (1.27 mm costs more), and a distance from parts higher than 5.08 mm.

## 7. A defect that the review found

`--place` stops with `duplicate part refdes` or `part has empty refdes` on eight of the public boards, for example `watchy`, `ulx3s` and `One-Air-Max`.
No document asks for this, but it prevents placement on those boards. Item 352 corrects it.
