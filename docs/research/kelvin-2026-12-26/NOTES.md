# Kelvin PCB design review, 26 December 2026

Kelvin combines six views with a router and a circuit simulator.
The most useful change for HyperRoute is the choice of nets after a route preview.
A user can keep two routes and reject a third.
The remaining copper needs a new check because the routes can depend on each other.

## Evidence and limits

I ran [Parallel CLI pro-fast](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028bb3ef898b04723b8).
The query covered the product, its hardware workflows, physics, outputs, costs, rights and limits.
Parallel verified version 0.2.5. It described 0.2.6 as a proposal.
The [release record](https://github.com/hridaya423/kelvin/releases/tag/v0.2.6) confirms the 0.2.6 beta release on 26 December.
I used that release and its manual for the decisions below.

I checked the public documents and the supplied video. I did not run Kelvin or reproduce its results.
The video does not identify a build.
The source numbers below identify the evidence for each decision.

| Source | Primary evidence |
|---|---|
| S1 | [Product](https://trykelvin.app/), [0.2.6 feature list](https://trykelvin.app/llms-full.txt), [project](https://github.com/hridaya423/kelvin/blob/v0.2.6/README.md), [release and limits](https://github.com/hridaya423/kelvin/releases/tag/v0.2.6) |
| S2 | [Price and rights](https://trykelvin.app/pricing/), [license](https://github.com/hridaya423/kelvin/blob/v0.2.6/LICENSE) |
| S3 | [Window and data transfers](https://trykelvin.app/manual/window/), [editor](https://trykelvin.app/editor/), [keys](https://trykelvin.app/manual/keyboard-shortcuts/) |
| S4 | [Schematic](https://trykelvin.app/manual/schematic/), [board and physics](https://trykelvin.app/manual/board/), [checks](https://trykelvin.app/manual/checks/) |
| S5 | [Router and test sets](https://trykelvin.app/autorouter/), [speed and memory](https://trykelvin.app/speed/), [KiCad comparison](https://trykelvin.app/kicad/) |
| S6 | [Import table](https://trykelvin.app/manual/from-kicad-and-altium/), [format guide](https://trykelvin.app/compare/), [differences from KiCad](https://github.com/hridaya423/kelvin/blob/v0.2.6/docs/deviations.md) |
| S7 | [Fabrication and assembly](https://trykelvin.app/manual/fabrication/), [3D](https://trykelvin.app/manual/3d/), [CLI](https://trykelvin.app/manual/command-line/), [CI](https://trykelvin.app/ci/) |
| S8 | [Agent controls](https://trykelvin.app/manual/ai/), [MCP](https://trykelvin.app/mcp/), [process limits](https://github.com/hridaya423/kelvin/blob/v0.2.6/docs/ax/mcp.md), [circuit review](https://trykelvin.app/design-review/) |
| S9 | [Simulator checks](https://github.com/hridaya423/kelvin/blob/v0.2.6/docs/parity/12-programs.md), [X-ray study](https://github.com/hridaya423/kelvin/blob/v0.2.6/docs/progress/030-xray.md), [calculators](https://github.com/hridaya423/kelvin/blob/v0.2.6/docs/progress/calc.md) |

### Product, price and data

Kelvin is an independent Rust port of KiCad 10.0.8. It opens and saves KiCad 10 files.
The beta supports Windows x64, Apple silicon and Linux x86-64.
The macOS package has a signature and Apple notarization. The Windows and Linux packages have no code signature.

The release lists crashes and incomplete KiCad 11 support. For example, Kelvin preserves some drill charts without a display.

The editor, CLI and local MCP server cost USD 0 for personal and commercial use.
Kelvin requires no account. An optional model provider can charge separately.

GPL-3.0-or-later applies to Kelvin. Distribution of the software carries license and source obligations.
Use of the editor alone does not put an independent board under the GPL.
Libraries, models and third-party designs can have separate terms. This review includes no Kelvin code or media.

The design tools work offline. The release describes a daily use count that the user cannot disable.
The manual says that Kelvin queues counts offline for later transfer. Two other data switches start on.
The agent can send design data to its provider. A data sheet search can disclose part numbers.

HyperRoute must keep item 286. The engine and both plugins must work without external network access.

Keep optional requests in the separate helper of Phase BE. Require approval of the destination and fields for each transfer.

### What the video shows

I used FFprobe and FFmpeg on Windows. The H.264 video lasts 28.17 seconds at 30 frames per second.
The image measures 1628 by 924 pixels. The file contains stereo AAC audio at 48 kHz and 192 kb/s.

The audio peak was −1.5 dB. I used visual evidence only.
I examined half-second samples and 55 frames from the scene detector. I checked the board controls at full resolution.

| Time in seconds | Direct observation |
|---|---|
| 0–4 | A close view shows an IC, its leads and copper. The image changes to a populated RoyalBlue54L Feather board. |
| 4–8 | A split control puts the PCB beside the 3D view. The camera moves to an LED. The montage shows Board, Schematic, Gerber, 3D, Footprint and Symbol. The sheet identifies D3. |
| 8–9 | The panel shows layers, objects, nets, visibility, mask opacity and presets. The footer shows grid, zoom and active layer. Three dashed lines join six endpoints. |
| 9–12 | Command+J opens the agent bar. The selector shows Claude. The request reads “Route the last 3 connections.” |
| 12–15 | Animated copper reaches VDD, USB and A1. The animation gives no solver settings or accuracy data. |
| 15–17 | The result reads “3 of 3 routed” and “No new violations.” The Discard control stays visible. Three checked rows show `/Debugger/nRF52_VDD` at 3.1 mm, `/Debugger/USB.VBUS` at 18.7 mm and `/Connectors/ANALOG.A1` at 3.2 mm. The user selects “Keep 3 routes.” The board highlights the new copper. |
| 17–21 | “Open in Blender” appears. Parts descend onto a bare board. The view rotates. This sequence does not establish an automatic animation export. |
| 21–28.17 | The titles claim “9.3× faster than KiCad” across 106 CLI jobs and “Free and open source.” A logo ends the clip. |

The clip shows no SPICE plot, heat map, field solver or independent DRC report.
The manual confirms two independent cameras and optional linked selection.
The montage does not establish six simultaneous live panes.
The footage shows all three routes together. S4 and S5 confirm the separate choice for each net.

### Physics and validation

- **Circuit simulation.** Kelvin supplies ngspice. The sheet supports probes and temporary component values. The CLI can run a workbook, sweep a value and export JSON or CSV.
- **Model limits.** The separate netlist command accepts R, C, L, V and I elements. The attached agent path limits model files to 16 MiB each and 64 MiB per run. Its 2 GiB process limit depends on the platform.
- **Simulation evidence.** S9 reports 546 equal vectors across 31 projects. The KiCad corpus lacks S parameters, poles and zeros, and distortion cases. The project used separate ngspice tests for those analyses.
- **X-ray.** The user selects a source and enters loads. The solver uses filled copper and a steady supply. It estimates heat in still air. It cannot predict startup peaks or high frequency noise.
- **DC evidence.** S9 reports 76 Glasgow pins within 0.3 mV of a published comparison. The study assumes values for via wall thickness and material properties. It lists gaps for copper graphics and pad layers without flashes.
- **Heat evidence.** S9 gives 28.16 °C without chip heat. The result rises to 44.5 °C with the stated loads as chip heat. The assumptions change the result.
- **Crosstalk.** The user selects two traces and can exchange their roles. Driver resistance, voltage step, rise time and input capacitance can start as estimates. The model covers straight outer traces over one plane.
- **Coverage.** Kelvin omits vias, arcs, inner spans and copper between traces from that estimate. It also omits mask and adjacent pours. The five terminals of the SPICE model are A1, A2, B1, B2 and REF.
- **Impedance.** The board stack determines the width for a target impedance. An assumed dielectric thickness can change the answer. These calculations do not establish full wave simulation or mechanical analysis.

### Evidence for comparisons

S5 reports 767 identical saves without edits and 349 upgrades that match KiCad.
Those results apply to the project corpus.
The video median uses 106 whole commands. The site adds 15 steps and 17 estimates to list 138 jobs.
These figures do not measure HyperRoute or the speed of the router alone.

S5 reports 19 complete boards out of 21 for Kelvin and 4 for `Freerouting`.
Its wider study reports 31 and 7 complete boards out of 41.
The project used a build before 0.2.4 and repeated 23 cases on the release.
A report limit hid possible new length errors on one board.

Dense boards can retain open nets. The automatic router uses through vias and can separate pairs.
A clean DRC result alone gives no assurance of a good return path.

S8 reports 78.4% fewer tokens in total across eight tasks. KiCad used fewer tokens on two tasks.
The data sheet study reports detection of about six faults in ten.
Neither figure establishes a general cost or accuracy guarantee.

## Disposition

I checked HyperRoute at `b99eefc9` and the three separate plans for Phases BE, BF and BG.
The decision tables use **final numbers** for all items. The last table gives the temporary numbers on this branch.

“Built” identifies an implementation. “Planned” includes work in progress.
“New” identifies a Phase BH item. “Exclude” gives the reason for no item.

The comparison includes the [route preview](../../../kicad_plugin/hyperroute_ipc/route_preview.py), [input contract](../../../include/kr/board_input.hpp) and [schematic writer](../../../include/kr/schematic_writer.hpp).
I also checked the [impedance functions](../../../include/kr/board_audit.hpp), [DC model](../../../include/kr/thermal_dc.hpp), [PEX](../../../src/pex_extract.cpp) and [CLI exit codes](../../../include/kr/cli.hpp).

The [MCP tool](../../../tools/design_query_mcp.py), [visual report](../../../tools/visual_report.py) and [package checks](../../../tools/release_manifest.py) define further limits.

### Workspace, agents and project files

| Capability | Source | Decision and scope |
|---|---|---|
| KiCad board, project, rules, schematic and sync | S1, S4 | Built 65, 67, 198, 400. |
| Native panes, GPU canvas, two cameras, layer controls, net colors, grid, zoom and 3D | Video 4–9, S3 | Planned 415–417, 439, 444, 451–453. |
| Sheet, library symbol, footprint and part selection across views | Video 4–8, S3 | Planned 419–422, 443. |
| Actual plot beside the selected PCB pad | Video 6–8, S7 | New 494. The montage suggests this link. It does not prove it. |
| Part, command, net and check search | Video 8–9, S3 | Planned 418, 437, 440. |
| Revision history, undo, redo, save, stale results and format changes | S1, S3 | Planned 415, 437, 438, 449. |
| Multiple projects, welcome pages, tabs, key sets, menu aliases and updates | S1, S3 | Exclude. These preferences add no design check. Automatic updates conflict with offline use. |
| Comparison of board revisions and BOM selection in 3D | S3, S7 | Built 109, 322, 413. |
| Review anchors, rule changes and pictures for pull requests | S1, S7 | Built 398. Planned 321, 323, 412. The release identifies a separate Action tag for pictures. |
| Three-way merge with a visual choice for each conflict | S1, S3, S7 | New 483. Exclude remote Git operations. They require separate authority. |
| Multiple layouts with one root schematic | S4 | New 482. A parts list cannot specify a different stack. |
| Sheet wires, buses, labels, fields, blocks, annotation and error locations | S4 | Planned 419, 420, 422, 450, 454. |
| Part edits, repeated circuits, pin checks and board sync | S4, S8 | Built 195, 198, 310, 400. Exclude guesses about a missing schematic. Pad numbers alone do not identify symbol functions. |
| DXF outline, holes, slots and mask edits from a script | S8 | Exclude unrestricted geometry edits. A drawing alone cannot specify copper rules. Planned 426, 445, 446 cover rule areas and pad checks. |
| Automatic arrangement of selected schematic parts and wires | S4 | New 484. Preserve every pin group. |
| Library part creation and model checks | S4, S7 | Built 401 for footprints. Planned 402, 443, 449, 455 for models and library edits. |
| Local vendor ZIP with symbol, footprint and model | S1, S7 | New 485. Start with KiCad records inside the archive. |
| LCSC lookup, part search, alternatives and optional data sheet access | S4, S7 | Planned 430–434, 463. Exclude automatic library or model downloads. |
| Read-only summaries, queries, checks and claim verification | S8 | Planned 409, 441. The local tools exist. The agent comparison remains open. |
| View selection, recent edits, proposed changes and local DRC differences | S8 | Planned 415, 437, 441. Exclude automatic transfer of edit history across projects. |
| Agent setup, session history, project permissions and command execution | S8 | Exclude general agent management. Use the permission boundary of 430 for each request. |
| Agent bar, model selection, live review, approval and cancellation | Video 9–17, S8 | New 472 for route requests. Reuse 430, 441. |
| Data sheet citations, uncertain results, dismissals and skipped parts | S4, S8 | New 481 for circuit evidence. Built 157, 388 cover local data and layout examples. |
| Agent file writes, live attach, unrestricted scripts, trusted edits and client setup | S7, S8 | Exclude. File mode can save without individual approval. Keep the query interface read-only. |
| Plugin manager, project scripts, HTTP libraries, remote Git and telemetry | S1, S3, S7 | Exclude. Item 286 protects local use. Do not execute code from a project. |
| Free editor, packages, support terms and model fees | Video 22–28, S1, S2 | Exclude. These are distribution terms. Keep the HyperRoute license. |

### Routing and analysis

| Capability | Source | Decision and scope |
|---|---|---|
| Placement, locks, relative moves, alignment and block control | S4 | Built 42, 46, 195. Planned 428, 464, 467, 468. |
| In-place edits, selection filters and common properties | S1, S4 | Planned 416, 435, 439, 452. Exclude exact key sequences and array shortcuts. |
| Point measurements, circles, arcs and pad distances | S1, S4 | Planned 427, 468. Built 312 for electrical delay. |
| Zone cleanup and local ratsnest display | S4 | Built 68, 139 for copper. Planned 421, 439, 467 for selection and visibility. |
| Stack, classes, local rules, zones, cutouts, refill and clearance display | S4 | Built 56, 67, 68. Planned 424–426, 469, 470. |
| Trace bends, via spans, layer changes, walkaround, shove and collision checks | S4 | Built 66. Planned 243, 423, 436, 469, 470. |
| Parallel traces with staggered vias and one acceptance | S4 | New 473. Kelvin documents groups of 2 to 64. Item 70 supplies guidance only. |
| Drag of a pair or part with attached traces | S4 | New 474. Exclude automatic displacement of nearby parts under decision 41. |
| Pair paths, meanders, length and skew | S4 | Built 57–60, 69, 366, 368. Planned 408 for further limits. |
| Pad entry, track cleanup, teardrops and via grids | S4, S7 | Built 16, 68, 71, 139. Keep the protection for locked copper. |
| Whole board, native plans, arrays, escape, pairs and incremental routes | S4, S5 | Built 6, 15, 55, 57, 70, 72, 174. Planned 370 for direct native input. |
| Selection before a run, dashed opens, progress, stop, diff and undo | Video 8–17, S4 | Built 52, 63, 387. Planned 171, 273, 275, 276, 441. |
| Net choice after a run, lengths, failure list, discard and one undo | Video 15–17, S4, S5 | New 471. Recheck the selected subset after refill. |
| Dry run, timeout and retry | S7 | Built 63 for preview and 360 for time limits. Built 86 for stop and resume. Exclude retries that depend on time. |
| Refuse output after partial completion | S7 | New 491. The current CLI can write a partial route. |
| Override of checks, weaker widths and pair separation | S1, S5, S7 | Exclude. Protect class floors and pair intent. |
| DRC, ERC, parity, exclusions, severity, stale checks and navigation | S4 | Built 198, 277, 351. Planned 420, 437, 440, 470. Exclude silent rule changes. |
| Named signals, impedance targets, width per layer and live readout | S4, S7 | New 475. Reuse the solver of 71 and the classes of 429. |
| Calculator models for cables, coax and waveguides | S9 | Exclude. The board stack does not define these structures. |
| Thermal maps, voltage loss, current density, loads and width repair | S4, S9 | Built 45, 49, 117, 118, 156, 188, 306, 325. |
| Select the worst load and preview a width correction in 2D and 3D | S4, S9 | New 477. Repeat the solution for all affected loads. |
| Parallel runs and coupled SPICE subcircuits | S4, S9 | Built 338, 403. Planned 404 for analysis of the waveform. |
| Exchange driver and receiver roles and show the excluded spans | S4 | New 476. Use the actual port map. |
| Operating point, DC, AC, transient, noise and device models | S4, S7, S9 | Planned 404 for analysis and 405 for acceleration. Exclude a second netlist language and executable model plugins. |
| Probe, tuner, workbook, sweeps, plot cursors, Fourier results and exports | S4, S7, S9 | New 478. |
| S parameters, poles, zeros and distortion | S9 | New 479. Require explicit backend support. |
| IBIS buffer and package models | S9 | New 480. |
| Router and CLI speed, memory and AI cost claims | Video 21–24, S5, S8 | New 495 for a common router comparison. Exclude vendor speed and cost targets. |

### File exchange, fabrication and assembly

I selected two text formats for the first new readers. The Allegro reader already recognizes EAGLE XML.
EasyEDA Standard permits a local JSON input without a project archive.
The manual also lists JLCEDA and Lepton EDA as variants of EasyEDA and gEDA.
Exclude these aliases until separate fixtures confirm the dialects.

The two choices limit the first set of format tests. They do not imply that the other formats lack value.

| Capability | Source | Decision and scope |
|---|---|---|
| KiCad version changes and partial KiCad 11 support | S1, S6 | Built 136. Planned 162, 311, 449. Keep KiCad 10.0.9 as the reference. |
| Allegro and Altium board input | S6 | Built 164–166, 168. Planned 313 for session return. |
| EAGLE XML boards | S6 | New 492. Keep the Allegro check for the shared `.brd` extension. Exclude legacy binary files. |
| EasyEDA Standard boards | S6 | New 493. Read local PCB JSON. Exclude ZIP input until the reader can identify every archive member. |
| CADSTAR, CircuitMaker, CircuitStudio, EasyEDA Pro, Fabmaster, gEDA, PADS, P-CAD and SolidWorks PCB boards | S6 | Exclude for now. Each extra dialect needs its own rule map and independent fixture. |
| Altium, CADSTAR, EAGLE, EasyEDA, EasyEDA Pro, gEDA, LTspice and PADS schematics | S6 | Exclude for now. A board conversion cannot verify library units or sheet connectivity. |
| Batch conversion and comparison with previous plots | S1, S6 | New 486 for the independent check. Exclude automatic replacement of a source project. |
| Gerber, job file, drill and ZIP inspection | S7 | Built 147, 167, 190, 272, 399. Planned 411 for the offline viewer. |
| Board recovery from plots | S7 | Built 164, 167, 168 for limited input. Exclude invented names, editable zone intent and default rule approval. |
| Fabrication profiles, preflight, file checks, order data and manifests | S7 | Built 270, 329, 330, 373. Planned 263, 331, 414, 445–448 for limits and geometry. |
| Variant differences, common plots, positions and assembly diagrams | S1, S7 | New 488. Reuse the checks of 199 and 200. |
| One or two board types on a panel, tabs, rails, holes and scores | S7 | New 487. Item 268 reserves space only. |
| Offline HTML BOM, pin one, front and back views and check marks | S1, S7 | New 489 for progress by part. Item 458 covers cable steps. |
| Studio stills, selected part views, STEP, GLB, materials and camera controls | Video 0–8, S7 | Built 378, 413. Planned 402, 417, 442–444. Exclude decorative glow and false package marks. |
| Product and Hero PNG files, mask previews, lights and close views | S7 | Planned 442, 444 for local pictures. Exclude automatic subject choice. A designer can select the part. |
| Editable Blender scene and separate parts | Video 17–21, S7 | New 490. Exclude the promotional animation and logo. |
| PCB3D, BREP, XAO, PLY, STL, STPZ, U3D, 3D PDF and VRML | S7 | Exclude extra writers. STEP and GLB cover the planned mechanical and display workflows. |
| KiCad CLI aliases, jobsets, plots, netlists, ODB++, IPC-2581 and additional CAD formats | S7 | Exclude duplicate exporters. Use KiCad for these outputs. Keep the independent checks of 147 and 270. |
| PDF, SVG, DXF, PostScript, drill maps, Gerber job files and IPC-D-356 | S7 | Built 147, 167, 270 for checks. Exclude a second plot engine. |
| CI checks, plugin trials on copies and review images | S1, S7 | Built 63, 198, 277. Planned 171, 323. Exclude automatic publication and external plugin execution. |

## Integration for merge-train-19

Use Phase BH and Wave 49 after the three earlier phases.
Change provisional Wave 46 to Wave 49. Add 56 to each local Phase BH number.

Local item 416 depends on local item 415. After integration, item 472 must depend on item 471.

Keep dependencies through item 414 unchanged. Add the final dependencies in the last column only after the number change.
Regenerate the graph and both lists with `python3 tools/plan_graph.py`.

Phase BE uses 415–444. Phase BF uses 445–466 for Sprocket.
Phase BG uses 467–470 for placement from the schematic.
The provisional drafts of BF and BG both start at 415.
The disposition tables already use the final numbers.

The numerical limits in Phase BH are proposed tests for HyperRoute. They are not specifications from Kelvin.

| Local item | Final item | Additional dependencies in the final plan |
|---|---|---|
| 415 | 471 | 415, 425 |
| 416 | 472 | 430, 441 |
| 417 | 473 | 423, 469, 470 |
| 418 | 474 | 415, 436, 467 |
| 419 | 475 | 423, 429 |
| 420 | 476 | 421, 429 |
| 421 | 477 | 415, 417, 429 |
| 422 | 478 | 419, 421 |
| 423 | 479 | None |
| 424 | 480 | None |
| 425 | 481 | 432, 437 |
| 426 | 482 | 415, 422 |
| 427 | 483 | 415, 438, 449 |
| 428 | 484 | 420, 450 |
| 429 | 485 | 443, 449, 455 |
| 430 | 486 | 446 |
| 431 | 487 | None |
| 432 | 488 | 421 |
| 433 | 489 | None |
| 434 | 490 | 417, 455 |
| 435 | 491 | None |
| 436 | 492 | None |
| 437 | 493 | None |
| 438 | 494 | 416, 421, 446, 451 |
| 439 | 495 | None |
