# Sprocket source review

26 December 2026

Sprocket connects an AI agent to hardware and software tools.
It has its own KiCad display code and a router for cable diagrams.
Its PCB command starts KiCadRoutingTools.
The two routers have different functions.

## Scope and evidence

- We read [Sprocket at commit `233697e1e119153881124c45ef9d0d4a29311b12`](https://github.com/spikonado/sprocket/tree/233697e1e119153881124c45ef9d0d4a29311b12).
- We compared HyperRoute at `b99eefc9` with the [plan](../../PLAN.md) through item 414.
- We read Phase BE at `b9496776` in the separate Train 18 worktree. It covers items 415 to 438.
- We checked the six additional items at `f6e824f4`. Phase BE now ends at 444.
- We inspected source files and test cases. We did not run Sprocket, its installers, its tests or its external tools.
- We copied no code, fonts, designs or component models into HyperRoute. We make no claim about speed, route completion or board quality.

**Number key.** BE identifies the native workspace proposals. BF identifies the new proposals in this checkout.
The brief tests require consecutive numbers from one.
This checkout uses wave 46 and BF 445 to 436.

For Train 18, the PR Steward must place BF after BE.
If BE still ends at 444, use wave 47 and items 445 to 466.
Update the BF references and dependencies at the same time.
Keep the BE numbers unchanged.

Use BE 415 for BF 449 and 421. Use BE 416 and 439 for BF 452.
Use BE 417 and 419 for BF 453.
Use the BE 419 sheet view for BF 450 and 424.
Use the BE 443 mechanical view for BF 456.

These dependencies cross branches. Add the numeric links after both phases share one item table.

## Parallel CLI research

[Run `trun_a9856c0370424028abb0216221919392`](https://platform.parallel.ai/play/deep-research/trun_a9856c0370424028abb0216221919392) used `parallel-cli research run -p pro-fast --text`.
The run completed on 26 December 2026.
The request covered the repository, license, interfaces, architecture, data structures, algorithms, tests and limits.
It asked which ideas apply to a local deterministic C++ editor and PCB router.

Parallel identified the Rust scene generator, the external PCB router and the viewer protocol.
It recommended separate display geometry, version checks, a spatial index and independent checks of proposed edits.
It also identified the risk of a change to project rules.
A successful command alone gives no proof of connectivity.
The table below records the disposition of these recommendations.

Parallel reported an FSL notice on a repository page.
The [README] and [Cargo manifest] at the exact commit agree on `AGPL-3.0-only`.
The [license] contains GNU AGPL version 3.
We found no basis at this commit for a future Apache license.

The [third-party notices] give separate terms.
KiCad uses GPL-3.0-or-later.
The KiCad libraries use CC-BY-SA-4.0 with a design exception.
The notices identify MIT terms for KiCadRoutingTools and kicad-python.
The included Newstroke subset uses CC0.
The notices exclude the CJK ideographs from this subset.

## What the sources show

### Application and external tools

The [workspace][Cargo manifest] separates the agent, host, server, CLI, transcript store and KiCad reader.
The [desktop and web clients][projects] show project files, threads and design views.
The [CLI] accepts a prompt, a file or standard input.
It sends the final text to standard output and progress to standard error.
A timeout requests cancellation.
A terminal run cannot ask a question or start a purchase.

The [integration] registers five commands and a [PCB guide].
The [release manifest] selects integration 0.8.0 and KiCad 11.0.0-rc1.
The [launcher] starts the external `py_router/route.py` for `kicad-route`.
The [installer] also handles model export and schematic netlists.
The [API inspector] lists Python signatures.
The [image tool] combines external copper images, KiCad DXF graphics, net labels and DRC markers.

The guide recommends a headless API server and a patched tool set.
It warns about library aliases, project file names, missing operations and a zone with several polygons.
It also warns that external scripts can reduce project limits.
These statements describe that tool set.
They do not establish the behavior of KiCad 10.0.9 or HyperRoute.
The proposed checks use KiCad 10.0.9.

### Geometry and display

The [reader] keeps the input text and reuses a flat tree for each board record.
Each node holds byte offsets and the index of the next node at the same level.
The [board reader] collects layers, nets and geometry.
The [outline code] joins chains at both ends and uses the depth of each ring to identify holes.
It drops open chains from the display.
The [geometry code] sets a 0.005 mm chord error and clips polygon rings against half planes.

The [ring code] checks the span, file flags and saved zone links.
It indexes track capsules in 1 mm cells by net and layer.
It scans large shapes separately.

The [pad code] separates layer shapes from drill geometry.
The [polygon code] offsets a union to preserve joins.
The [stackup code] sums thickness in nanometers.
The [text code] uses stroke glyphs and accounts for markup.

The [scene writer] emits `SPKS` version 3.
JSON metadata precedes aligned arrays of segments, circles and triangle vertices.
A segment uses 24 bytes. A circle uses 20 bytes. A triangle vertex uses 12 bytes.
Image data follows the arrays.

The [decoder] checks buffer lengths, page links and image ranges.
Display coordinates have finite precision.
A display triangle cannot certify clearance.

The [host] records each sheet path and version, even after a failed read.
The [cache] holds four recent entries per cache instance.
The [model writer] reduces a board to the data for component export.
The [loader] combines rapid file changes and retries after a watch update.
The [worker] retains the previous view after a failed decode.
It rejects a net map for another revision.

The [renderer] limits repeated opacity effects within a pass.
The [layer order] puts near copper above far copper.
The [hit index] assigns primitive indices to a bounded grid after the first frame.
It favors objects other than zones, then the upper layer, then the smaller object.

The [schematic graph] groups wires, labels, junctions and pins per sheet instance.
It uses KiCad netlist names and scoped labels.
A label alone cannot prove a physical connection.

### Cable diagrams and parts

The [wire schema] describes parts, pins, rails and ordered steps in a local `.wiring.json` file.
A [tool hook] requests checks on that file type.
The checker joins endpoints with a disjoint set.
It checks unknown pins, power shorts and incompatible voltage levels.
It infers some roles from names and uses a 0.5 V difference for some logic checks.
Those estimates cannot replace device limits.

The [diagram layout] reserves part boxes, pin exits and rail rows.
It tries space factors of 1, 1.5 and 2.25.
The [wire router] uses A* with a priority queue, direction states and a Manhattan distance estimate.
The extra costs are 4 for a bend, 3 for a wire intersection and 2 for a join.

It tries short spans first and moves failed wires to the front for up to three attempts.
A branch can join only a wire that the current step already shows.
An unresolved line carries an overlap flag.
The [checklist] lets the user isolate parts and steps.

The [parts tool] normalizes case and spaces for exact order codes or manufacturer part numbers.
It merges offers by code and returns up to five matches.
It ranks assembly offers by library class and uses stock from both sources in the sort.
It limits concurrent JLCPCB requests and retries after a rate limit.

It selects the last applicable price break.
For a quantity below the first break, it uses the first price.
It can replace absent stock with zero.
A missing quantity and confirmed zero stock need separate states in HyperRoute.

### Verification limits

The [board tests] cover layer order, removable rings, arcs, pad stacks, text and aperture margins.
The [scene tests] cover buffer alignment, large polygons and union offsets.
The [sheet tests] cover repeated instances, hidden pins, transforms and mixed labels.
The [image comparison] compares each raster mask with the other mask after a two-pixel expansion.
It reports missing and extra marks separately.
It skips duplicate page numbers and can omit a page without a unique export.

The [diagram tests] check paths and joins.
The [wire tests] check electrical faults.
The [offer tests] check exact matches and separate prices.
The [CLI tests] and the [CI workflow] document interface and build checks.
We read these cases. We have no execution results.

## Decisions for HyperRoute

“Implemented” identifies a function that HyperRoute already supplies.
“Planned” includes partial work.
“New” identifies a separate result that the earlier plan lacks.
“Exclude” gives the reason to omit an idea.

The proposals extend the source ideas. The PCB guide gives instructions. We found no proof that it automates all checks.

| Source feature or instruction | Decision | HyperRoute evidence or action |
|---|---|---|
| [Agent tools], threads, task delegation, cloud history and remote control | Exclude | A general agent service exceeds the local design scope. |
| [Hardware] cards, file links, local reports and linked object views | Implemented | Items 170, 277, 382 and 413 link evidence to the board. |
| Search, filters, layer controls, camera state, ruler, net highlights and cross-probes | Planned | BE 416 to 419, 421, 427 and 435 cover the [viewer protocol] and [search]. |
| Worker isolation, revision checks, late results, undo, snapshots and checks after save | Planned | BE 415, 417, 420, 422, 437 and 438 cover these actions. |
| Agent queries and proposed electrical classes | Planned | Item 409 and BE 429 and 434 require local evidence. |
| CLI tasks, login, subscription, automatic updates, remote analytics and purchases | Exclude | These require a service or a commercial account. Keep the engine offline. |
| Structured results, progress, cancellation and restart | Implemented | Items 85, 86, 277 and 369 cover local jobs. |
| Pinned tool bundles, patched KiCad, release hashes and installers | Exclude | Items 110, 136 and 162 govern compatibility. Do not distribute another KiCad installation. |
| API server, IPC edits, preview and one undo step | Planned | Items 7, 92 and 295 cover editor integration. BE 415 and 422 cover local edits. |
| Installed API signatures and enum lists | New BF 466 | Compare calls in `hr_kicad.py` with the actual package. Item 110 checks installation data. |
| Format change before save, project library tables and accidental symbol aliases | New BF 449 | Item 198 checks schema and zone parity. Compare library identity after a private save. |
| Same project name, project rules, native files, schematic edits, netlist and parity | Implemented | Items 65, 186, 198, 310, 374 and 400 preserve the circuit and rules. |
| Large board records with reusable subtree storage | New BF 465 | Item 355 raises the limit. `src/kicad_pcb.cpp` still builds a full tree. |
| Native curves, polygon holes, contour offsets, stackup and pad transforms | Implemented | Items 56, 65, 90, 190, 315, 326 and 389 cover the base geometry. |
| Other curved outline readers and unsupported graphics | Planned | Item 377 and BE 419 cover the remaining readers. |
| Omit an open edge chain or use display defaults as physical facts | Exclude | Items 104 and 272 require explicit board checks. |
| Layer-specific copper on plated holes | New BF 445 | `src/copper_density.cpp` excludes uncertain rings. Compare each layer with an independent plot. |
| Margin inheritance, paste ratios, pad stacks and face-specific via covers | New BF 446 | Items 327, 353 and 401 lack a native-to-Gerber comparison of complete apertures. |
| Versioned flat arrays, stroke text, image ranges and opacity per layer | New BF 451 | Define a common read-only display format. BE 417 covers the graphics thread. |
| Deferred spatial index, hit order and access to objects below the first hit | New BF 452 | Compare the index with a direct scan. BE 416 covers basic selection. |
| Reduced model export, negative file dependencies and recent scenes | New BF 453 | `src/scene_export.cpp` exports models. Reuse them after an unrelated edit. |
| Sheet instance paths, local labels, netlist names and pending cross-probes | Planned | Items 310 and 400 supply net data. BE 419 to 421 cover the views. |
| Two-way sheet image comparison | New BF 454 | Check every instance and small local defects. BE 419 checks pin positions. |
| Local crop, net labels, units, error markers and before and after images | Implemented | Items 119, 170, 382 and 413 cover these reports in `tools/visual_report.py` and the query tools. |
| Optional fabrication view and stable review links | Planned | Items 411 and 412 cover the remaining inspection work. |
| Custom symbols, package generation, pin one and pad dimensions | Implemented | Items 197, 400 and 401 cover library output and orientation. |
| Parametric STEP and GLB packages | Planned | Item 402 covers generated models. |
| External model dimensions, lead contact and side view | New BF 455 | Check third-party models against native pads and drills. |
| Layer focus, selection filters, board colors and still images | Planned | BE 439, 442 and 444 cover the display controls. |
| Library edits and static case interference | Planned | BE 443 checks the final assembly. |
| [Mechanical guide] for bosses, plug travel, cable bends and sections | New BF 456 | Check the path to the final position and the minimum cable radius. |
| General CAD authoring, Blender, generic mesh viewers and firmware installation | Exclude | These tasks exceed PCB design and verification. |
| External module pins, wire steps and transitive shorts | New BF 457 | Extend terminal checks across separate boards. Do not join nets by name. |
| Right-angle wire layout, visible branches, part focus and checklist | New BF 458 | Draw assembly steps. Reserve the PCB router for physical copper. |
| Logic limits from pin names or a fixed voltage difference | Exclude | Item 204 requires explicit limits. |
| Part identity, data sheets, stock freshness, lifecycle and substitutes | Planned | Items 43, 157 and 199 supply local data. BE 430 to 434 cover optional services. |
| Assembly and component offers, private stock and quantity breaks | New BF 463 | Calculate costs from local offers. BE 431 and 440 cover stock and part counts. |
| Direct calls to undocumented seller endpoints and a combined stock total | Exclude | Rights and independent inventories require confirmation. Use BE 430 and 431. |
| Pin limits in power states, rail drop, component stress and bypass paths | Implemented | Items 44, 188, 203, 204 and 342 supply individual checks. |
| Every permitted plug and supply order | New BF 459 | Generate the states that item 204 needs. |
| Boot straps at the sample instant | New BF 460 | Item 397 checks access. Item 410 compares interfaces. Neither establishes the sampled level. |
| Fixed and adjustable feedback paths | New BF 461 | `src/current_infer.cpp` estimates output. Check the required topology and voltage range independently. |
| Fuse and regulator limits at minimum tolerance | New BF 462 | Item 44 caps estimates. Check the uncapped load against the guaranteed limit. |
| Reference layouts, repeated channels, functional regions, bypass capacitors and connector direction | Implemented | Items 47, 101, 103, 195, 328 and 388 cover these methods. |
| Placement of crystals, terminations and protection parts | Planned | Item 336 covers the pin-specific rules. |
| Common center lines and equal pitch | New BF 464 | Measure deviations inside a specified group. Allow deliberate spaces. |
| Trial routes, single-area corrections, pad access and review of costly nets | Implemented | Items 53, 61, 120, 127 and 138 supply the evidence. |
| Interchangeable pins and schematic updates | Planned | Items 125 and 256 to 262 cover authorized swaps. |
| BGA and QFN escape, coupled pairs, impedance, guides, bus order and locked critical paths | Implemented | Items 56 to 60, 70, 72, 122 and 186 cover these stages. |
| Pair names that KiCad can miss | New BF 447 | `discover_diff_pairs_by_name` accepts DP and DM. Check KiCad recognition separately. |
| Project rule reduction, unconditional via-in-pad and automatic net renames | Exclude | Items 66, 67 and 186 protect fabrication and design intent. |
| Plane priorities, switch nodes, quiet islands, keepouts, thermal contacts and return vias | Implemented | Items 68, 116, 140, 192 to 196, 252, 344 and 359 cover the checks. |
| Reserve plane access before other nets and include return paths in the search | Planned | Items 230, 237 and 367 cover these route changes. |
| Fixed ground layers, one via per ground pad and universal gap rules | Exclude | Stackup, current, return paths and local rules differ by board. |
| Cleanup, jogs, bundle spacing, slivers, vias, redundant copper and dead ends | Implemented | Items 71, 138, 139, 190, 191 and 361 cover review and cleanup. |
| Further checks of dangling copper, selected nets and actual fill contacts | Planned | Items 275, 395 and 396 cover these cases. |
| Repeat a refill after teardrop creation | New BF 448 | Compare consecutive fills. Item 414 compares the saved and first new fill. |
| Ignore exit code as proof, compare open net identities, preserve user copper and check shorts | Implemented | Items 50, 52, 108, 186, 310, 318 and 320 cover independent checks. |
| Route logs, checkpoints and stage rollback | Implemented | Items 86, 174, 277 and 369 preserve job state. |
| Thermal, power and signal review after DRC | Implemented | Items 45, 49, 140, 188, 338, 341, 343 and 406 cover separate risks. |
| Hidden values, no visible board references and one mandatory artwork style | Exclude | Respect the designer's visibility choice under item 337. |
| Sheet text and fabrication references inside body outlines | New BF 450 | Check collisions on both assembly faces and on each sheet. |
| Fabrication export, parts list and placement output checks | Implemented | Items 147, 199, 200, 270 and 272 check the deliverables. |
| Source tests, fixture comparisons and CI by changed files | Implemented | Items 88, 106, 145, 314 and 393 cover test infrastructure. BF 454 adds image evidence. |

## Primary sources

The links in this review use the inspected revision.
Start with the [PCB guide], [reader], [wire router] and [parts tool].

[README]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/README.md

[Cargo manifest]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/Cargo.toml

[license]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/LICENSE.md

[third-party notices]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/THIRD_PARTY_NOTICES.md

[projects]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/docs/use/projects-and-threads.mdx

[CLI]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/docs/reference/cli.mdx

[integration]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/integrations/kicad/integration.json

[PCB guide]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/integrations/kicad/skills/designing-pcbs/SKILL.md

[release manifest]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/integrations/kicad/releases.json

[launcher]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/integrations/kicad/installer/launchers.rs

[installer]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/integrations/kicad/installer.rs

[API inspector]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/integrations/kicad/kipy-api.py

[image tool]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/integrations/kicad/kicad-view.py

[reader]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/sexpr.rs

[board reader]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/board.rs

[outline code]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/outline.rs

[geometry code]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/geometry.rs

[ring code]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/board/flash.rs

[pad code]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/board/pad.rs

[polygon code]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/scene/polygon.rs

[stackup code]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/board/stackup.rs

[text code]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/text.rs

[scene writer]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/scene.rs

[decoder]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/kicad-viewer/scene.ts

[host]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-host/src/kicad_scenes.rs

[cache]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-host/src/kicad_cache.rs

[model writer]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/models.rs

[loader]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/kicad-viewer/scene-loader.ts

[worker]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/kicad-viewer/worker.ts

[renderer]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/kicad-viewer/renderer.ts

[layer order]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/kicad-viewer/layers.ts

[hit index]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/kicad-viewer/pick-index.ts

[schematic graph]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/schematic/connectivity.rs

[wire schema]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/convex/lib/wiring.ts

[tool hook]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-agent/src/tools/wiring.rs

[diagram layout]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/wiring/layout.ts

[wire router]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/wiring/route.ts

[checklist]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/components/wiring-view.tsx

[parts tool]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-agent/src/tools/parts.rs

[board tests]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/board/tests.rs

[scene tests]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/scene/tests.rs

[sheet tests]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-kicad/src/schematic/tests.rs

[image comparison]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/tools/kicad/schematic-diff.py

[diagram tests]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/wiring/layout.test.ts

[wire tests]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/convex/lib/wiring.test.ts

[offer tests]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-agent/src/tools/parts/tests.rs

[CLI tests]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/crates/sprocket-cli/src/tests.rs

[CI workflow]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/.github/workflows/build-test.yml

[Agent tools]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/docs/use/agent-tools.mdx

[Hardware]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/docs/use/hardware.mdx

[viewer protocol]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/kicad-viewer/protocol.ts

[search]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/apps/web/src/lib/kicad-viewer/find.ts

[Mechanical guide]: https://github.com/spikonado/sprocket/blob/233697e1e119153881124c45ef9d0d4a29311b12/integrations/solidcraft/skills/designing-cad/SKILL.md
