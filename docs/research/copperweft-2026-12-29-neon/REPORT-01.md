# Copperweft Evolution Since Version 0.6.0

## Executive Summary

- **The main change is interoperability, not a new router.** Between the specified commits, 13 commits introduced KiCad 10 import, a separate project-rule comparison, and manual reference placement. The routing and placement implementations themselves are unchanged at the endpoints. [1] [31] [32]
- **There are three releases and one subsequent merge.** v0.6.1, v0.7.0 and v0.7.1 were followed by the FDTD diagnostic in `b277da94`; the latter is not part of v0.7.1. [2] [1]
- **KiCad comparison is not a manufacturing waiver.** Import preflight estimates supported source-project checks separately; saved rules, board markers and export checks retain Copperweft’s fabrication profile. [14] [21]
- **Format 4 protects new aperture data, but not all new metadata.** Independent openings or relative paste margins trigger format 4; a manual silk offset alone does not. Older software may therefore save a lower-format project while discarding that offset. [22] [5]
- **Assembly-mode silk is conditional.** Valid manual labels are reserved before automatic labels, but JLC assembly output may enlarge, relocate or omit them; inspect the actual manufacturing files. [17] [17] [5]
- **Reported parity is bounded.** The maintainer reports 48 matching project-rule error-count comparisons and 49 matching unconnected-count comparisons against KiCad 10.0.5; exclusions, custom constraints and some thermal geometries remain outside that result. These runs were not independently reproduced for this report. [6]
- **Treat `DESIGN.md` cautiously.** It is unchanged from the baseline and still says that only project format 1 exists; the actual reader accepts formats 1–4. Use the pinned source and current README for evolved behavior. [8] [22]

**Scope and evidence.** This report compares v0.6.0 `3b146f32` with HEAD `b277da94`, as of **29 December 2026**. Dates below are UTC. The commit comparison, Git trees, source and tests establish code and history; PR descriptions establish what contributors **reported** testing, not an independent test run. Identical source blobs establish endpoint stability, not identical behavior for newly imported inputs or different settings. [1] [2]

## Release, Pull Request, and Workspace Timeline

**The complete mainline sequence is 13 commits.** PR numbers below link to dated descriptions and discussions; commit prefixes identify the merged mainline commits. [1] [1] [1] [1]

| UTC date | Mainline commit / PR | Evolution |
|---|---|---|
| Dec 22 | `0e555d62`, #80 | Unsaved-work and AI-revert confirmations; correct current UI values, batch undo and thermal-via 3D display; routing-width synchronization. |
| Dec 23 | `5e6e847e`, #69 | Linux CJK fontconfig fallback; PR opened before v0.6.0 but merged afterwards. |
| Dec 23 | `55b8b20b`, #81 | Windows AI executable discovery, per-run guide file, PowerShell and sandbox handling. |
| Dec 23 | `ff2c7a51`, #82 | Version bump; v0.6.1 published 02:17. |
| Dec 24 | `2a19a01f`, #84 | Per-request AI reference attachments, subject to a 64 MiB aggregate limit. |
| Dec 24 | `34f2a067`, #85 | Japanese text alignment using actual font metrics and a test-only font subset. |
| Dec 24 | `13c2543c`, #86 | KiCad 10, repeated hierarchy and aperture geometry; closes issue #83. |
| Dec 24 | `ae1bf484`, #87 | Large-schematic overview decluttering, with details restored on zoom. |
| Dec 24 | `a7aa25ec`, #88 | Compare supported KiCad project checks separately from production checks. |
| Dec 24 | `436c8493`, #89 | Version bump; v0.7.0 published 02:38. |
| Dec 29 | `00213af1`, #90 | Per-component silk offsets, compact and vertical references. |
| Dec 29 | `e3669b26`, #91 | Version bump; v0.7.1 published 05:11. |
| Dec 29 | `b277da94`, #92 | Post-release FDTD radiation-quality diagnostic; solver and reported efficiency values were not changed by this PR. |

The repository’s issue index lists one issue, **#83**, closed by #86. The reporter’s actual `Strait.kicad_pcb` was unavailable to the maintainer, so the issue’s closure is not a test of that specific board. There were no open PRs at the snapshot. [26] [25] [36]

**Unmerged work.** #71, a Linux Nix flake and development shell, was closed unmerged on Dec 23: the maintainer cited inability to maintain Nix support, not a demonstrated defect. The author reported an approximately **1.8 GB** dependency closure and had not tested a real GPU or interactive input. The only other closed-unmerged PR in the inventory was historical #5, closed Dec 15, before this comparison, and superseded by #6. [3] [3] [30]

**Review evidence matters.** In #80, a review reproduced clicks through an overlay into the routing canvas, stale track width after external rule reload, and split undo for a joint deletion; the follow-up addressed them. In #81, a review found an existing guide file could be overwritten, a non-executable Unix candidate could mask a usable executable, and extended UNC paths could lose their root. The follow-up is reported as fixing these. A one-off save-lock failure was explicitly described as an **unverified hypothesis**, not an established cause. [29] [28] [28]

**Workspace and dependency graph.** Both endpoint trees contain the same **19 `copperweft-*` crates plus `xtask`**. The architecture remains a permissively licensed lower layer and GPL application layer. Internal version requirements changed from 0.6.0 to 0.7.1, without a new internal crate edge in the compared manifests. The app gained direct edges to `tempfile`, `skrifa`, and macOS `objc2`/`objc2-app-kit`; comparison of the lockfiles found no new external package-name/version pairs, so new *direct* edges should not be confused with new resolved packages. [8] [9] [10]

| Crate | Endpoint evolution, excluding version-only manifest edits |
|---|---|
| `units`, `geom` | Rust implementations unchanged; integer units and geometry remain foundational. |
| `model` | Adds independent openings, paste-ratio data and per-component silk metadata; moves shared stroke text from `fab`. |
| `rules` | Implementation unchanged; application import code constructs the selected new rule interpretation. |
| `drc` | Adds comparison counts, local-gap handling and thermal information on DRC items. |
| `circuit` | ERC and netlist-derived schematic implementation unchanged; imported symbols and board data can nevertheless alter results. |
| `edit` | Adds undoable `Change::SetSilkOffset`; other editing code is stable at the endpoints. |
| `zone` | Fill implementation unchanged; imported zone boundaries, cached copper and pad data are richer. |
| `autoroute`, `place` | Rust source and tests unchanged; see the next section. |
| `io-kicad` | Board, schematic, graphic and footprint read/write changes for KiCad 10 and the new geometry. |
| `library` | Implementation unchanged; it consumes the changed KiCad reader/model. |
| `project` | Conditional format 4 and silk persistence, with tests. |
| `fab` | Exports independent mask/paste geometry and manual silk; its text API re-exports the model implementation. |
| `view` | Camera/viewport code changed; the interaction core otherwise remains in place. |
| `render` | Reference rendering and scale-dependent schematic overview changed. |
| `solid` | 3D mask/legend data and thermal-via-as-header rendering corrected. |
| `i18n` | Translations updated for the new and revised UI. |
| `app` | Import orchestration and preflight, UI, AI, FDTD diagnostic and tests changed. |

The file comparison records **103 changed file records**, counting the moved silk source as one rename. This crate table is an endpoint source comparison, not a claim that dependent behavior is unaffected. [8] [37] [37] [37] [37] [37]

## Routing, Placement, Editing, and Silkscreen

**No new negotiated router, channel router or placement algorithm was introduced in this interval.** The two Git trees give identical blob IDs for `autoroute/src/lib.rs`, `place/src/lib.rs`, and application `autoplace.rs`, `local_route.rs`, `propose.rs`, `channels.rs`, `channels/hdi.rs` and `tidy.rs`; the other Rust files and tests in the autoroute and place crates also compare unchanged. This is stronger than relying on release notes. [31] [32] [31] [32] [31] [32] [31] [32]

For context, the existing autorouter uses grid search and PathFinder-style negotiated congestion, with historical cost for contested cells. Its `Terminal` can carry actual copper and keepout polygons rather than only bounding boxes, avoiding some false blockage. Existing `propose.rs::escape` necks down fine-pitch exits and checks board boundaries and existing copper. The existing placer minimizes half-perimeter wire length through attraction, spreading, seeded annealing, repair and polish; locked parts are excluded from moves. These are **baseline capabilities**, not discoveries introduced by #86–#92. An unchanged algorithm can still produce a different answer when a newly imported board changes its geometry or rules. [38] [38] [39] [40] [8]

The application also has separate, pre-existing dense-board paths. `channels.rs::route_channels` requires an unrouted, top-side assembly, at least four layers, a rectangular outline, complete placement and no keepouts; it uses a **25 µm** candidate grid, wide-first routing, up to 12 retries and refill/connectivity repair. `channels/hdi.rs::route_hdi` uses a **50 µm** grid and separate trace, microvia and drill clearance masks; permitted layer jumps and fixed via sizes depend on fabrication rules. These constraints do not establish general HDI support. In particular, the older `DESIGN.md` description of only through vias is not a complete description of this separate HDI path. [11] [11] [11] [12] [12]

**Interactive changes are narrower.** In `layout.rs::replace_rules`, #80 updates the drawing width after rules are replaced only if it was following the old default; a deliberate manual override remains. In `copperweft-edit/src/lib.rs`, #90 adds `Change::SetSilkOffset`, whose inverse restores the previous value. The inspector scopes its controls to one selected component; the GUI test checks one undo entry for a drag, reset and undo. [24] [41] [42] [23]

**Silk geometry and priority.** `model/src/silk.rs::SilkOffset` stores a board-axis vector from the component origin plus compact and vertical flags. Compact uses at most **0.5 mm** text height in standard mode, with widened glyph advance; vertical rotates strokes 90°. A smaller export height is respected. The old `fab/src/text.rs` stroke implementation moved into the model and is re-exported by `fab`, enabling shared geometry rather than a new external font. [43] [43] [43] [17] [37]

In `fab/src/export.rs::legend`, standard mode accepts manual placement without assembly clearance checks. JLC mode uses at least **1.0 mm height**, **0.15 mm stroke** and **0.15 mm** obstacle inflation; it reserves fitting manual labels first, then tries automatic positions above, below, right and left. If none fits, it records the omission; outline segments may also be omitted. Consequently, a compact on-screen label is not a promise that the assembly Gerber will retain its size or location. The PR reports tests for manual priority and a local visual check, not inspection of every possible board. [17] [17] [17] [5]

## Geometry, Rules, DRC, ERC, and Manufacturing Layers

**The key design is two interpretations of the same imported geometry.** `app/src/kicad_board.rs::settings` reads net-class clearance, track width, via diameter and drill, exact assignments, and selected board minima. Class dimensions are routing defaults; explicit minimum track and via sizes are constraints. Imported clearance floors class values. For edge clearance, hole-to-hole spacing, through drill and annular ring, a stricter project minimum can tighten the fabrication profile; a more permissive project value is retained for comparison rather than weakening the factory floor. Unknown or ambiguous class patterns are rejected rather than silently interpreted as literal names. [13] [13] [13] [13]

`preflight.rs::compare_limits` reports `project_drc_errors`, `project_errors_by_rule` and, where applicable, `limit_comparison`; the latter distinguishes project-limit, fabrication-limit and fabrication-only counts. `drc::comparison_error_counts` returns counts rather than a production report. Connectivity is compared separately, and factory-specific via-process checks are not presented as KiCad parity. Warning/ignore severities filter mapped project counts; malformed comparison-only settings can make the estimate unavailable without automatically blocking import. Normal saved rules, DRC markers and export gates remain separate. [14] [14] [15] [18]

The comparison has deliberate KiCad-specific boundaries. A **500 nm** clearance shortfall is accepted in the comparison while **501 nm** is an error; the ordinary check remains strict in the regression test. Contact/overlap is still protected. Bare round non-plated holes can use a separate hole gap; plated pads do not get that relaxation. A local KiCad pad clearance can replace that item’s class value in the *comparison*, subject to the board minimum. Normal Copperweft DRC instead treats local clearance as a lower bound and treats same-component pad gaps against the fabrication floor. Zero edge clearance is represented as 1 nm for comparison so touching the edge is still rejected. [15] [15] [15] [14] [21]

**Cached zone thermals are an estimate, not a general topology proof.** `kicad_board/thermal.rs::starved` counts intersections of cached same-net, same-layer fill islands with the pad perimeter, deduplicates shared vertices, and counts qualifying same-layer track exits. It skips a zero-crossing case because that can mean either a solid connection or no fill at the pad. The test exercises one versus two islands and a track exit; arbitrary isolated-spoke and solid/missing-relief cases remain ambiguous. The zone-fill engine itself did not change. Imported cached copper follows KiCad’s previous rules; export refills it using Copperweft rules, so compare both states. [20] [20] [20] [18] [21]

**Apertures are independent of electrical copper.** `model/src/footprint.rs::Opening` stores a footprint-local polygon, side and mask-versus-paste flag. `Pad` separately stores absolute mask/paste expansion, no-mask/no-paste flags and `paste_ratio_ppm`. `Pad::paste_outline` applies the relative allowance per local axis using integer arithmetic before placement; export then applies absolute paste expansion. A ratio of −10% per edge therefore scales a dimension to approximately 80%, before the absolute margin and rounding. Pad overrides take precedence over footprint and board defaults. [44] [16] [16] [21]

`fab::export::package` transforms independent windows with their component and writes the appropriate front/back Gerber; DNP suppresses paste, while drilled pads do not receive normal pad-derived paste. A margin that removes the entire pad aperture returns an error rather than silently manufacturing an empty stencil. The source test checks a rotated, back-side example, override precedence, region counts and a read-back dimension. Existing Gerber and Excellon readers verify the subset the writers emit; they are not general-purpose importers. [17] [17] [18] [34]

**Parity and limits.** The #86 author reported that five hierarchical examples matched **3,516 pin assignments**, but the initial DRC counts differed substantially—for example, the `video` example had **0 KiCad versus 57 Copperweft errors**. After #88, the maintainer reported **48** imported projects matching supported per-rule counts, **49** boards matching **216** unconnected items, and 15 rejected inputs in a 64-input set; 11 production exports succeeded, 31 were preview-only and seven blocked. Those are author-reported fixture results, not a universal parity guarantee. KiCad’s individual exclusions, custom rules, arbitrary thermal topology, some class fields and source drawings are not evaluated or are omitted. The importer rejects several unsupported fabrication features, including microvias and certain machining or filling settings; blind and buried via endpoints may be retained without approving their manufacture. [25] [6] [21] [21]

The `copperweft-circuit` ERC implementation did not change in this interval. Richer imported symbols can change its inputs, but the PCB-derived netlist is not proof that an imported schematic is electrically equivalent to the source. Check the original schematic and board parity independently. [31] [32] [21]

## Schematics, Persistence, Libraries, and Exports

**One netlist remains the electrical authority.** KiCad 9 and 10 board formats use different net representations; `io-kicad/src/board.rs::read_board` accepts the documented board versions and resolves the physical board. `schematic.rs::read_hierarchy` loads each child occurrence by full UUID instance path, resolves its reference and unit, and lays flattened named blocks on one schematic. It requires project-local canonical `.kicad_sch` files and rejects cycles or excessive hierarchy: up to **256 instances**, **32 levels**, and **64 MiB** of child data. The test reuses one child as U1 and U2 and checks distinct placements and two PCB-netlist pins. [45] [19] [19] [18]

This is a pragmatic single-source-of-truth design, not preservation of the original drawing. Sheet wires, graphical annotations, power symbols, schematic-only objects and sheet-placement rules are omitted; Copperweft regenerates wires from the PCB netlist. Multi-unit gates sharing a reference are grouped, and ambiguous paths or references without a board component fail. #87 makes large views more legible below **3 px/mm**, prioritizing selected nets, block titles and references; details return when zoomed in. [21] [19] [27]

**Version selection is feature-dependent.** `project/src/lib.rs` reads versions **1–4** and refuses newer versions. On write, v2 is needed for stored classes, pad copper offsets or local rules; v3 for slots, multiple board outlines, zone cutouts or pad-restricting keepouts; v4 for independent openings or a relative paste ratio. Otherwise it writes the lowest applicable earlier version. The v0.6.0 source already supported up to v3; `DESIGN.md`’s statement that only v1 exists is stale. [22] [22] [37] [8]

`placement.json` holds component placements and optional `silk_offset`; it is restored when reopening, and the editor can undo the change. Because `silk_offset` alone is not in `needs_v4`, an older reader may accept the file and later drop the unknown field on save. Back up projects before opening them in older builds. Footprints remain referenced with project-local copies and digests, and routing is separated into locked and regenerable files; the schematic file stores placements, not an independent wire netlist. These mechanisms predate the interval, although the new data passes through them. [22] [22] [22] [22] [8]

**Fabrication and verification.** Existing Gerber X2, Excellon, job, BOM and placement output persists; #86 extends geometry reaching mask/paste files, and #90 changes legend generation rather than replacing the Gerber or drill format. Plated and mechanical slots can use Excellon G85; partial via spans have separate drill files. Import preflight distinguishes blocking errors from omissions requiring `--allow-loss`, saves `kicad-import.json`, then reopens and compares the imported board and settings. The #88 author reported checking **2,571 routed segments**, **1,997 drill hits**, and **432 placement records**, in addition to Gerber structure and manifests; these are reported checks, not a substitute for independent fabrication review. [21] [21] [14] [6]

## Synthesis

**Recommended engineering choices for an independent deterministic CPU tool:**

1. **Separate source fidelity from production authorization.** Preserve the imported rule values and severity metadata, but expose a distinct fabrication result that cannot be replaced by a source-parity count. Test project minima below, equal to and above the factory floor; ensure changing a source severity never removes a production blocker. The `0.05 mm` versus `0.11 mm` annular-ring test is a concrete starting point. [18] [14]
2. **Test numerical boundaries, not just nominal layouts.** Reproduce the 500/501 nm clearance boundary, zero-gap contact, plated versus bare holes, local pad rules and same-component pads. **Hypothesis:** a single global epsilon applied to both source-parity and fabrication checks would misclassify at least one of these cases; test it rather than adopting it. [15] [15]
3. **Keep geometry, intent and provenance separate.** Model independent stencil windows separately from copper; retain cached imported fills separately from refillable boundaries; version fields according to whether an old reader can preserve them. **Hypothesis:** a version guard covering only apertures but not optional silk metadata permits a silent downgrade on an older save; exercise an actual old-reader round trip before relying on compatibility. [16] [17] [22] [5]
4. **Use instance identities and differential fixtures.** Test repeated child sheets, duplicate references, missing instance paths, symlink escape, cycles and each size limit. Compare pin membership against an independently exported schematic netlist, not merely against the imported board that supplied Copperweft’s own connectivity. [19] [19] [25]
5. **Make automatic labels explain their compromises.** Reserve valid manual positions before automatic ones, expose all omissions and inspect final layer artwork. Test two competing manual labels, bottom-side transforms, board cutouts, small export heights and compact text under JLC rules. A conservative bounding-box rejection can be safe but may omit a geometrically feasible label; that is an engineering hypothesis to measure, not a reported bug. [17] [17] [17]
6. **Preserve determinism but do not infer convergence.** Fixed seeds, integer coordinates, stable ordering and byte-for-byte output tests are useful existing mechanisms. Negotiated routing can still stop with opens; a deterministic result is not necessarily a feasible or manufacturable one. Test hard cases and report failure instead of treating convergence as guaranteed. [40] [8]
7. **Keep diagnostics distinct from physical guarantees.** Post-v0.7.1, FDTD flags radiation estimates when late accepted-power, outward-flux or dielectric-loss drift exceeds **2%** of final accepted power. The code calls this a sensitivity check, not an efficiency-error bound; the PR reports 20 tests and nine unchanged design replays. Treat a non-provisional result as a reason for further validation, not as measured antenna performance. [7] [33] [33]

Overall, the strongest transferable change is the **two-track import contract**: preserve what the source design means as far as supported, separately enforce the target process, and publish where the comparison is incomplete. The main risks are lossy hierarchy or metadata, cached-versus-refilled copper, overly broad parity claims, and trusting preview artwork rather than the exact production package. [6] [21]

## References

1. *Comparing 3b146f32cbdb6fd0ed75cc75e2826c0b3a197806...b277da9462c5bd59667ff48e1299f17993e86502 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/compare/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806...b277da9462c5bd59667ff48e1299f17993e86502
2. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/tags?per_page=100
3. *Linux でビルドして起動できる Nix の flake を追加 by kaznak · Pull Request #71 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/71
4. *Linux で CJK のフォントが決め打ちのパスに無いとき fontconfig に尋ねる by kaznak · Pull Request #69 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/69
5. *Support per-component silkscreen positioning and compact vertical references by tdaira · Pull Request #90 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/90
6. *Reconcile KiCad project DRC with imported geometry and retain fabrication checks by tdaira · Pull Request #88 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/88
7. *Detect late changes in FDTD power and flag provisional radiation estimates by tdaira · Pull Request #92 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/92
8. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/DESIGN.md
9. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/Cargo.toml
10. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/Cargo.toml
11. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/channels.rs
12. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/channels/hdi.rs
13. *Kicad Board*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/kicad_board.rs
14. *Kicad Board*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/kicad_board/preflight.rs
15. *Copperweft Drc*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-drc/src/lib.rs
16. *Copperweft Model*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-model/src/pad.rs
17. *Copperweft Fab*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-fab/src/export.rs
18. *Kicad Import*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/tests/kicad_import.rs
19. *Copperweft Io Kicad*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-io-kicad/src/schematic.rs
20. *Kicad Board*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/kicad_board/thermal.rs
21. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/README.md
22. *Copperweft Project*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-project/src/lib.rs
23. *Window Use*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/tests/window_use.rs
24. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/layout.rs
25. *Support KiCad 10 project import by tdaira · Pull Request #86 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/86
26. *(Feature request) Support Kicad 10 project import · Issue #83 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/issues/83
27. *Improve wire and label readability in large schematic overviews by tdaira · Pull Request #87 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/87
28. *Windows で AI に頼めるようにする by tdaira · Pull Request #81 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/81
29. *作業を失う操作に確認を入れ、AI に頼めない理由と現在の値を表示し、3D の放熱ビアの誤表示を修正 by tdaira · Pull Request #80 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/80
30. *A phone-class board as an example, and what the router needed to lay it by tdaira · Pull Request #5 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/5
31. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/git/trees/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806?recursive=1
32. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/git/trees/b277da9462c5bd59667ff48e1299f17993e86502?recursive=1
33. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/fdtd/solver/radiation.rs
34. *Copperweft Fab*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-fab/src/gerber/reader.rs
35. *Release Copperweft v0.7.1 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/releases/tag/v0.7.1
36. *Issues · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/issues?q=is%3Aissue
37. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/compare/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806...b277da9462c5bd59667ff48e1299f17993e86502
38. *Copperweft Autoroute*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-autoroute/src/lib.rs
39. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/propose.rs
40. *Copperweft Place*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-place/src/lib.rs
41. *Copperweft Edit*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-edit/src/lib.rs
42. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/inspector.rs
43. *Copperweft Model*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-model/src/silk.rs
44. *Copperweft Model*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-model/src/footprint.rs
45. *Copperweft Io Kicad*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-io-kicad/src/board.rs
