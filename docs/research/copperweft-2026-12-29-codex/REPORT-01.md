# Copperweft Baseline-to-Head Independent Architecture Audit

## Executive Summary

- **The delta is real and bounded**: `main` was at **b277da9462c5bd59667ff48e1299f17993e86502**, committed **2026-12-29 14:48:44 UTC**. The specified v0.6.0 commit was made **2026-12-21 14:29:02 UTC**. The pinned comparison contains **13 commits and 103 changed files**, with the baseline an ancestor. [32][5][1][2]
- **Routing was not newly introduced**: the autorouter, placer, geometry, units, circuit, rules, library and zone **`src` trees have identical Git tree IDs** at both endpoints. Several app routing files are identical too; changed dependencies and callers can nevertheless alter end-to-end behavior. [50][51][50][51]
- **The substantial CAD change is import and checking**: KiCad 10 and bounded hierarchical-sheet import, retained mask/paste openings and a separate project-rule comparison were added after baseline. They do not establish complete KiCad round-trip or fabrication equivalence. [16][17]
- **The search is bounded and heuristic**: ordinary routing uses weighted grid A*, negotiated congestion and rip-up; `Unreachable` can include an exhausted search budget, not just a proved impossibility. [8][7][7]
- **Checks have deliberate blind spots**: manually owned connections can be omitted from the open check, and missing symbol data leaves some ERC judgments undecided. A clean result is not a proof of circuit behavior or manufacturability. [18][27]
- **The latest release is not HEAD**: v0.7.1 points to `e3669b2`; HEAD adds the merged but subsequently untagged FDTD power-drift diagnostic. The API and web lists showed **zero open PRs and zero open issues** at inspection. [3][4][33]
- **Evidence is static, not a qualification run**: source tests and author-reported results were read, not executed. The author’s external HDI study files and one reported KiCad board were unavailable; do not treat reported results as independent reproduction. [38][16]

## Scope, provenance and change inventory

The baseline is v0.6.0 at the specified commit; it was published **2026-12-21 14:34:50 UTC**. The immutable comparison and GitHub’s branch and commit APIs establish the endpoints. Times below are UTC commit dates, not necessarily PR creation or release dates. The 13 comparison commits match the merge SHAs of 13 merged PRs; a PR can have been opened before the baseline. [1][1][2][45]

| Commit date | Commit | Merged PR | Change |
|---|---|---|---|
| 2026-12-22 | 0e555d6202 | #80 | Loss confirmations, current UI values and thermal-via display |
| 2026-12-23 | 5e6e847e2a | #69 | Linux CJK fontconfig fallback |
| 2026-12-23 | 55b8b20bba | #81 | Windows AI startup and command handling |
| 2026-12-23 | ff2c7a5199 | #82 | Version bump to v0.6.1 |
| 2026-12-24 | 2a19a01fec | #84 | Per-request AI attachments |
| 2026-12-24 | 34f2a0678f | #85 | Japanese UI text alignment |
| 2026-12-24 | 13c2543cca | #86 | KiCad 10 and hierarchical-sheet import |
| 2026-12-24 | ae1bf48487 | #87 | Large-schematic overview rendering |
| 2026-12-24 | a7aa25ec17 | #88 | Imported project-rule comparison and DRC refinements |
| 2026-12-24 | 436c8493b2 | #89 | Version bump to v0.7.0 |
| 2026-12-29 | 00213af1ee | #90 | Manual component-reference silkscreen placement |
| 2026-12-29 | e3669b268d | #91 | Version bump to v0.7.1 |
| 2026-12-29 | b277da9462 | #92 | FDTD late-power-drift diagnostic |

Post-baseline releases are **v0.6.1**, published 2026-12-23 02:17:18 UTC; **v0.7.0**, 2026-12-24 02:38:32 UTC; and **v0.7.1**, 2026-12-29 05:11:43 UTC. Their tags point respectively to `ff2c7a5`, `436c849`, and `e3669b2`. The final diagnostic commit is after v0.7.1, despite the workspace still declaring version 0.7.1. [34][35][36][3][37]

There were **no open PRs or open issues** in the public lists. Historical proposal status matters: font fallback PR #69 was opened before baseline and merged afterward; the Nix packaging proposal #71 was closed **without merging**. KiCad 10 request #83 was closed with #86. None is evidence of an open issue now. [45][44][16]

### Crate-by-crate map

The source-tree comparison below means identity or difference of each crate’s **`src` directory**, not a guarantee that manifests, tests, inputs or behavior through dependencies are identical. The source tree contains 19 crates; the application is GPL-3.0-or-later and the reusable layer is MIT OR Apache-2.0. [6][50][51][50][51]

| Crate | Role and endpoint delta |
|---|---|
| `app` | GUI/CLI orchestration, AI, routing and checks; **changed** for the listed PRs. Core `propose`, channel/HDI, local repair, tidy and autoplace files have unchanged blob IDs. |
| `autoroute` | General grid search and negotiation; **source unchanged**. |
| `place` | Attraction, spreading and annealing; **source unchanged**. |
| `geom` | Geometric predicates, polygons and operations; **source unchanged**. |
| `units` | Nanometres and angles; **source unchanged**. |
| `rules` | Classes, roles and fabrication limits; **source unchanged**, though imported settings differ. |
| `circuit` | ERC and derived schematic wiring; **source unchanged**. |
| `zone` | Fill, relief and island handling; **source unchanged**; callers and imported cached geometry changed. |
| `library` | KiCad-format part storage, provenance and verification; **source unchanged**; its importer dependency changed. |
| `model` | Board, netlist, footprint and pad data; **changed** for openings/paste data and reference-label options. |
| `drc` | Physical checks and spatial index; **changed**, notably the separate import-comparison path. |
| `edit` | Change sets, undo and follow geometry; **changed** for new editable data; `follow.rs` itself is unchanged. |
| `fab` | Gerber, drill and assembly output; **changed** for imported openings and shared reference artwork. |
| `io-kicad` | Footprint/symbol and board/project interchange; **changed** for KiCad 10 and hierarchy. |
| `project` | Versioned directory persistence; **changed** to support format 4 and new fields. |
| `render` | Screen-space board/schematic scenes; **changed** for overview and reference rendering. |
| `solid` | 3D board and component models; **changed** for openings, label output and thermal-via display. |
| `view` | Camera, selection and interaction; **source changed**. |
| `i18n` | Localized text and catalogues; **source changed**. |

The table identifies source changes, not a semantic proof for every changed line. In particular, unchanged `autoroute` does not mean the entire application is unchanged. The paired baseline tree and HEAD tree supply the comparison; the latter’s design document describes the layer boundaries. [6][50][51][50][51]

## Application, routing and placement

**The general router, channel router and HDI router are distinct paths that already existed at v0.6.0.** The app constructs a scene and unfinished-net set, resolves net classes, role priorities and allowed signal layers, and orders the tightest layer restrictions first. Nets with the same layer restrictions and **width-plus-clearance pitch** share a grid. Fine-pitch pad escapes, plane connections and via keepouts are prepared before proposals reach the router. The app tries four grid origins, including half-pitch shifts, when prior attempts stall; this addresses a real grid-alignment failure mode rather than providing a free-angle search. See app/src/propose.rs, lines 304–470. [9][9][10]

In autoroute/src/lib.rs, lines 336–515, pad copper is reserved for all nets before clearance claims, including pads of nets that later fail. Each net grows a multi-source tree from its first terminal to remaining terminal places; reached paths and access nodes join the tree. A local window starts with a **24-cell margin per iteration**, then retries the whole grid. [7][7][7]

The general search has eight planar directions plus a no-direction state per cell. Default costs are **1,000** straight, **1,414** diagonal, **800** against preferred direction, **300** per 45° turn and **20,000** per via. The app instead sets via cost to 1,000 times the integer number of grid pitches in 1.5 mm. The target-box octile heuristic has default weight **1.6** on its planar term, so the result is not guaranteed minimum-cost. Diagonal moves check both shoulder cells; a through-via can reach another signal layer in one move. A track step multiplies base-plus-history by one plus penalty times occupancy; via-land conflict and history are handled separately. [8][8][8][8]

Negotiation ordinarily begins at penalty **2**, increasing by 2 each iteration; explicit negotiation permits a free first pass. Contested cells accumulate **1,000** history units. Order rotates, and later rounds skip settled nets and prior failures. The saved best state minimizes contested cells before missing solutions; if necessary the worst contested nets are removed rather than returned overlapping. Library defaults allow **30** iterations; the app uses **8** for fast, **2,000** for full, or the requested negotiation limit, with early stopping, including 50 stagnant iterations. Each search has a **4,000,000-expansion** cap: an empty queue and hitting that cap both return no path, so the caller’s `Unreachable` is not a proof of geometric impossibility. The source’s broad order-independence comment should not be read as a proof: its actual loop rotates order and the app retries with failed nets first. [9][7][7][7][8]

The separate HDI path uses a **0.05 mm** grid, separate trace and via masks and span-aware jumps. Its preconditions include top-side components, one outline, four or six layers, filled/capped vias, and no zones or keepouts; existing tracks or vias require repair mode. Repair keeps existing copper fixed and treats connected islands as multi-tap terminals. In its own search, straight/diagonal steps cost 10/14, bends 14, and via types have separate prices; searches stop after **200,000 touched cells**, or **1,000,000** in the hard-price pass. Earlier passes may cross and accumulate history; the scheduled final pass uses hard prices, and residual conflicts are rejected. These are not the general router’s costs or guarantees. The companion channel path uses a cached-parent, Prim-like terminal tree. [23][23][23][23][23][24]

The app can accept a proposal and repeat route/check/tidy up to **four** outer passes. Tidy removes connectivity-redundant automatic copper, merges chains and tries fewer bends or shorter paths only when errors, warnings and opens do not worsen; zones are excluded from intermediate scores and checked after refill. Bounded local repair considers whole nets in a window, preserves other obstacles, and ranks opens, warnings, vias and length while requiring no new defects or increased per-net opens. It excludes, among others, fixed, RF and manually connected nets. [10][22][22][11][11]

Placement is likewise pre-existing: attraction, overlap spreading, seeded simulated annealing, another spread, bounded settling and legal polish. Defaults are 30 attraction rounds, 200 spread rounds and 40,000 annealing steps; multistart selects by movable overlap, outside distance, then half-perimeter wire length. Locked components do not move. Interactive follow repairs endpoints and slides segments, but **does not perform shove or clearance checking**; even locked copper can follow a moved component. The preview and final edit share a grouped undo. See place/src/lib.rs, lines 87–183 and edit/src/follow.rs, lines 1–58. [12][12][13]

## Geometry, validation and manufacturing

**Integer storage improves determinism, but it is not exactness at every stage.** `Nm` is signed 64-bit nanometres and angles are millidegrees; selected distance and intersection predicates use wider integer arithmetic. The segment implementation distinguishes exact comparisons from rounded closest points and truncated display lengths. Exact required clearance is accepted, because the violation test is strictly less-than. Fabrication coordinates are rounded to **100 nm Gerber** or **1 µm Excellon** steps; curves represented by polygons still inherit approximation error. The app deliberately uses a **3 µm row trim** and a **1 µm touch margin** to avoid boxing in adjacent fine-pitch pads: that is an app-grid qualification, not proof that every arbitrary geometric operation is exact. [42][28][28][6][9]

DRC checks clearance, edge, holes, annular rings, dimensions, keepouts and connectivity using a spatial index. A significant counterexample to “zero opens means all intended copper is connected” is explicit in drc/src/lib.rs, lines 15–23: items marked manually connected are not reported as unconnected even when physically disconnected. ERC checks driver conflicts, wired no-connects, dangling nets, undriven inputs, absent power sources and unknown pins; default power conflict is a warning, and missing symbol information can leave a net undecided. Neither proves electrical function. [18][18][27][27]

After baseline, #88 added a **separate count-only project-rule comparison** for import; it is explicitly not a fabrication report. It incorporates supported project severities, local clearances, edge conditions and cached-fill thermal interpretation while retaining production checks. Its author reported **48 imported projects** matching per-rule KiCad 10.0.5 error counts, and 49 boards matching unconnected counts; 15 inputs were rejected. This is a bounded author-reported comparison, not an independent run or complete rule parity. Earlier, before #88, #86 reported the `video` example as **0 KiCad versus 57 Copperweft errors** under different checkers/rules; the later supported-rule comparison is a different measurement, not evidence that all discrepancies and unsupported cases disappeared. [18][17][17][16]

The unchanged zone fill engine clips to board and edge clearance, subtracts keepouts and expanded other-net copper, removes narrow regions, forms thermal voids and optionally removes islands. Imported cached fills can be retained until a refill; export refills zones, so exported copper can differ from the imported source. Production export blocks all DRC errors plus unrouted, placement and schematic ERC problems; preview retains its listed physical stoppers but is not equivalent to production approval. [19][26][17][20]

The repository’s fabrication-connectivity test helper packages Gerber and drills, reads them with Copperweft’s own readers, constructs copper connectivity and compares it with pin locations. It is a test helper, **not an independent CAM sign-off or a check automatically proven to run on every export**. It gives each unassigned pin its own identity, but a declared net-tie aliases the named nets across the comparison; an extra bridge between those names can therefore be masked. The separate public review’s synthetic missed N/C-to-N/C bridge was in **another project’s checker**, not a demonstrated Copperweft defect. [21][31][31]

A concrete test limitation: the deterministic synthetic 100-net, four-layer benchmark asserts both greater than 95% completion **and** `is_complete()`, not merely 95%; that is an assertion in source, not a result reproduced here. The larger pattern-player tests expect six-layer completion but opens on four layers and are explicitly **ignored by default**. The author’s separate HDI study reported zero opens and zero DRC errors but **1,023 warnings**; its study board was not included. [46][47][38]

## Schematic, libraries and project persistence

**One logical netlist underlies both views, but it does not automatically establish physical parity.** The board owns the netlist; the saved schematic holds symbol placement, while wires and labels are derived from that netlist. Editing uses change sets and undo; the physical-board connectivity check remains separate. The baseline already included the schematic A* detour optimization from #78, so it is not a post-v0.6.0 improvement. At HEAD, overview rendering hides selected detail only when there are at least **40 symbols** and scale is below **3 pixels/mm**, while preserving electrical geometry and restoring detail on zoom. See model/src/board.rs and render/src/schematic.rs. [43][26][39][41]

Baseline KiCad board import accepted the KiCad 9 board format and linked a flat matching sheet. #86 added KiCad 10 board/schematic formats, repeated sheet instances and footprint copper, mask and stencil openings; hierarchy follows project-local paths, with limits of **32 levels, 256 instances and 64 MiB**. Connections are reconstructed from the PCB netlist, not restored from original schematic wires; annotations and other unsupported information are omitted or rejected. Thus an existing PCB/schematic mismatch can be hidden by the reconstructed view. The author reported **3,516** matching pin assignments across five demos, but the requester’s `Strait.kicad_pcb` was unavailable. Review the import loss report and compare against the original. [40][25][16][16]

The library stores symbols and footprints in KiCad formats with origin/evidence records and can generate parts from dimensional specifications. A `.cwft` directory separately stores netlist, placement, rules, locked and automatic routing, zones, symbols and project-local footprint copies; reads verify recorded digests and report library drift. Save uses a lock and staging/rollback protocol, but an interrupted installation can require manual recovery. The project writer selects formats 1–4 according to features: baseline’s maximum was **3**, HEAD’s is **4**, and independent openings or paste ratios require 4; it does **not** write every project as version 4. [48][26][29][49][26]

#90 added optional board-axis X/Y reference offsets, **0.5 mm** compact text and vertical orientation, saved with placement and shared by layout, 3D and Gerber. Automatic positioning remains for untouched components; JLC assembly mode may move or omit labels to meet its checks. Older versions may silently discard the new manual offsets on save, so preserve a backup and inspect artwork. The v0.6.1 UI work separately added confirmation before losing unsaved work and prevents deleting schematic components from the layout page. [14][14][34]

## Synthesis

Across **routing**, **interchange** and **manufacturing assurance**, the distinction is material: the central routing engines and many baseline algorithms are unchanged; import and comparison gained supported cases; neither a heuristic route nor a comparison count establishes physical or electrical correctness. For a production decision, retain the original design, review unsupported import data and schematic/PCB parity, refill and run production DRC/ERC, inspect Gerbers and drill spans in an independent CAM tool, and obtain manufacturer review. Treat manual-connect ownership, net ties, model/library evidence and warnings as explicit review items. [7][16][20][21]

**Limits of this audit:** only public text and static source were inspected. No project, tests, assistants, boards, libraries or release assets were installed or executed. Source tests and PR/release performance figures are assertions or author claims, not independent runtime results; the external HDI study and unavailable KiCad board could not be inspected. The crate map and principal execution paths are grounded in the pinned trees and selected files, but this is not an exhaustive verification of every changed line, every imported geometry or every fabrication rule. Branch and issue status can change after the inspection. [38][16][47]

## References

1. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/compare/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806...b277da9462c5bd59667ff48e1299f17993e86502
2. *Comparing 3b146f32cbdb6fd0ed75cc75e2826c0b3a197806...b277da9462c5bd59667ff48e1299f17993e86502 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/compare/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806...b277da9462c5bd59667ff48e1299f17993e86502
3. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/tags?per_page=100
4. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/commits/b277da9462c5bd59667ff48e1299f17993e86502
5. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/commits/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806
6. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/DESIGN.md
7. *Copperweft Autoroute*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-autoroute/src/lib.rs
8. *Copperweft Autoroute*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-autoroute/src/search.rs
9. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/propose.rs
10. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/layout.rs
11. *Local Route*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/local_route.rs
12. *Copperweft Place*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-place/src/lib.rs
13. *Copperweft Edit*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-edit/src/follow.rs
14. *Support per-component silkscreen positioning and compact vertical references by tdaira · Pull Request #90 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/90
15. *Detect late changes in FDTD power and flag provisional radiation estimates by tdaira · Pull Request #92 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/92
16. *Support KiCad 10 project import by tdaira · Pull Request #86 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/86
17. *Reconcile KiCad project DRC with imported geometry and retain fabrication checks by tdaira · Pull Request #88 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/88
18. *Copperweft Drc*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-drc/src/lib.rs
19. *Copperweft Zone*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-zone/src/lib.rs
20. *Board Tools*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/board_tools.rs
21. *Fab Check*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/tests/fab_check.rs
22. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/tidy.rs
23. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/channels/hdi.rs
24. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/channels.rs
25. *Copperweft Io Kicad*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-io-kicad/src/schematic.rs
26. *Copperweft Project*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-project/src/lib.rs
27. *Copperweft Circuit*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-circuit/src/erc.rs
28. *Copperweft Geom*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-geom/src/segment.rs
29. *Copperweft Project*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-project/src/transaction.rs
30. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/fdtd/solver/radiation.rs
31. *hyperroute/docs/research/copperweft-2026-12-22/NOTES.md at 386b85bdf07ac75de466140faca34024e1a55f8c · lfarrand/hyperroute · GitHub*. https://github.com/lfarrand/hyperroute/blob/386b85bdf07ac75de466140faca34024e1a55f8c/docs/research/copperweft-2026-12-22/NOTES.md
32. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/branches/main
33. *Issues · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/issues
34. *Release Copperweft v0.6.1 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/releases/tag/v0.6.1
35. *Release Copperweft v0.7.0 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/releases/tag/v0.7.0
36. *Release Copperweft v0.7.1 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/releases/tag/v0.7.1
37. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/Cargo.toml
38. *Add multi-start placement and negotiated HDI routing with blind microvia checks by tdaira · Pull Request #7 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/7
39. *回路図の迂回配線探索を高速化してインポート後の待ち時間を短縮 by tdaira · Pull Request #78 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/78
40. *Copperweft Io Kicad*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-io-kicad/src/board.rs
41. *Copperweft Render*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-render/src/schematic.rs
42. *Copperweft Units*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-units/src/length.rs
43. *Copperweft Model*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-model/src/board.rs
44. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/pulls/71
45. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/pulls/69
46. *Copperweft Autoroute*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-autoroute/tests/benchmark.rs
47. *Pattern Player*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/tests/pattern_player.rs
48. *Copperweft Library*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-library/src/lib.rs
49. *Copperweft Project*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-project/src/lib.rs
50. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/git/trees/b277da9462c5bd59667ff48e1299f17993e86502?recursive=1
51. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/git/trees/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806?recursive=1
