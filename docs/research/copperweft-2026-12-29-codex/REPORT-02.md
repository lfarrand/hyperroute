# Copperweft Workflow and Engineering Delta Audit

## Executive Summary

- **There is a material delta:** GitHub reports **13 commits and 103 changed files** after v0.6.0. The audited `main` head is **`b277da9462c5bd59667ff48e1299f17993e86502`**, dated **2026-12-29 14:48:44 UTC**. [1] [2] [5]
- **The released binary is not head:** v0.7.1 points to **`e3669b268d3daf7fe3c269137fba7f0c40897f84`**. The subsequent head commit adds an FDTD diagnostic; do not assume the v0.7.1 downloads contain it. [3] [5]
- **AI is an improved existing workflow, not a new agent platform:** the baseline already had provider subprocesses, a CLI guide, JSON operations, logging and a pre-request backup. The delta fixes Windows launch problems and adds request attachments and confirmations. No native MCP server was established from the examined tree, manifests and CLI. [7] [15] [16] [26]
- **Import is broader, not lossless:** KiCad 10 and flattened hierarchical sheets are new; the board netlist remains authoritative, original schematic wiring is omitted, and unsupported fabrication features can block import. [7] [6]
- **Engineering screens existed before the baseline:** coupled routing, bounded impedance estimates, current-width checks and antenna FDTD are not new. The new **2% late-power-drift flag** is a sensitivity warning, not a proof of simulation accuracy. [21] [20] [7] [24]
- **Reported verification is useful but not independent proof:** the maintainer reports **3,516 matching pin assignments** in five demos and **48 project-rule comparisons**, with important scope restrictions and an unavailable reporter board. Earlier checker results disagreed substantially. [10] [14]
- **Licensing is split:** the application is GPL-3.0-or-later; the **18 reusable crates** and repository `xtask` declare MIT OR Apache-2.0. The newly added Japanese test font has a separate OFL notice. Distribution obligations depend on what is actually shipped. [28] [29]

## Audit boundary and verified change history

The excluded baseline is commit **`3b146f32cbdb6fd0ed75cc75e2826c0b3a197806`**, committed **2026-12-21 14:29:02 UTC**. The v0.6.0 ref is an annotated tag object, which resolves to that commit; its release was published at **14:34:50 UTC**. The GitHub branch API identifies `main` as the default and returned the head above. The commit-pinned comparison reports head ahead by **13**, behind by **0**. [54] [2] [55] [56] [1] [2]

Intermediate releases were v0.6.1 on **December 23**, v0.7.0 on **December 24**, and v0.7.1 on **December 29, 2026**. The last tag points to `e3669b2`; `b277da9` follows it and is not merely another name for that release. The workspace still reports version **0.7.1** at head, so a version string alone does not distinguish them. [56] [56] [4] [3] [5] [57]

**Scope and access.** This is an independent *static* assessment of public text, not an independent execution or validation of the author's results. No project, board, library, asset or release archive was copied or installed, and the application and tests were not run. Results attributed below to maintainers are their reports. The original board in issue #83 was unavailable even to the maintainer, so the reported resolution is not a demonstrated fix for that particular file. A Nix flake in PR #71 was **closed without merging**, not a head capability. Private test data, downstream adapters, real fabrication results and unreported defects were unavailable. [11] [12]

## Agent workflows, GUI and recovery

**Baseline versus change.** At v0.6.0 the window already started Claude Code or Codex as a separate process; the assistant used the same `do` and `lib` CLI operations as a person, with a guide, saved project, queued requests, progress log and pre-request revert. The baseline README:447–504 and head CLI:111–185 show the boundary: design operations return structured JSON, not a documented native MCP protocol. I found no MCP-named component in the non-truncated pinned tree, no MCP dependency in the examined manifests, and no MCP CLI dispatch. This does **not** rule out a separately built adapter. [7] [26] [58]

**Implemented after baseline.** PR #81 reports that every Windows AI request failed in v0.6.0: executable discovery, a roughly **58,000-character** guide versus a **32,767-character** command-line limit, shell permissions and Codex sandbox selection were involved. Head uses per-run guide files and expanded discovery; the author reports successful Windows Server 2022 examples, not a general cross-platform guarantee. The Windows Codex sandbox has weaker network isolation; the documented offline switch is not a privacy guarantee there. A review-stage guide-file overwrite was reported and subsequently fixed **before merge**; it is not evidence of a head regression. [15] [15] [6]

PR #84 adds per-request PDF, image and text attachments, with a **64 MiB** shared draft/queue cap. The head README:483–494 says contents are captured on selection, may reach the provider or logs, and temporary copies can survive a crash. The PR's attachment handoff tests used a fake CLI; actual PDF/image interpretation depends on the provider and local tools. [16] [6]

**Review and loss prevention.** GUI placement/routing proposals permit per-item acceptance, while CLI proposals accept all at once and direct CLI edits are not normal undoable GUI actions. PR #80 adds close/quit and pre-AI-revert confirmations, grouped deletion undo, current-value display, and a fix for thermal vias shown as header pins. The new loss-of-work test:293–328 explicitly checks that revert discards subsequent manual edits and cannot itself be undone. Existing save recovery covers one previous save, not an archival backup; interrupted sequential replacement can require manual recovery. The adjacent library and work files are **outside** the AI project backup. Back up those too. [18] [8] [23] [6] [6]

PR #87 declutters large schematics at overview zoom; #90 adds individual silkscreen positioning, compact text and rotation. These are implemented usability changes, not evidence that all GUI tools have been independently user-tested. Manual silk can overlap in standard output, JLC mode can relocate or omit it, and older versions may discard saved offsets. [17] [13] [6]

## Verification, interchange and physical engineering

**KiCad interchange and DFM.** The baseline already imported KiCad 9 boards and flat matching schematics, with preflight, explicit approval of omissions, slots, multilayer zones and selected rules; it rejected hierarchy. Head adds KiCad 10 name-based nets and repeated hierarchical sheet instances, flattening them into named blocks. It also adds separate mask/paste openings and relative paste margins, saved in format 4. Old formats 1–3 remain readable by head; that does not imply old software can preserve new fields. See baseline README:688–707, head README:726–770, and the repeated-sheet regression test:1329–1382. [7] [6] [22]

The conversion is **not schematic or electrical round-trip equivalence**: it redraws from the PCB netlist, omits original sheet wires and some annotations, rejects microvias and several machining and aperture cases, and may substitute stackup defaults. Custom rules and individual KiCad DRC exclusions are not evaluated. Head's project-rule comparison is separate from Copperweft's production checks; exported zones are refilled. Gerber X2, Excellon, placement and BOM output, production gates and a separately marked non-manufacturing preview already existed; inspect actual artwork, connectivity, DRC and fab requirements independently. [6] [6] [6] [6] [7]

**Concrete counterevidence and claims.** PR #86 reported **3,516 pin assignments** matching KiCad netlists in five demos. At that stage it also reported KiCad/Copperweft DRC counts of **12/24** for the mixer and **0/118** for the ColdFire/Xilinx demo; the author says checkers and imported rules differ. Subsequent PR #88 reports **48 projects** matching *supported per-rule* counts using KiCad 10.0.5 and `--all-track-errors`, plus 49 boards matching unconnected counts; **15 of 64 inputs** were rejected, and only **11** were production-exported. These are different test stages and scopes, not contradictory measurements of the same final configuration or proof of universal parity. [10] [14]

**Signal, power, thermal and simulation.** Baseline signal.rs:625–653 already contains paired-track and bend/skew tests; the baseline guide also describes a bounded quasi-static impedance estimate and geometric ground/length checks. It explicitly does **not** model coupling, via delay, branches, impedance or plane connectivity in the matched-net screen. The baseline had an IPC-2221-based current/temperature-rise width estimate and missing-load gates, but its power panel excludes planes and vias. These are screens, not a PDN voltage-drop, transient, current-sharing or full thermal solution. I found no evidence in the examined interface of a general circuit/SPICE, PDN or thermal-field solver. [21] [20] [20] [52]

**Documentation conflict:** unchanged DESIGN.md:823–832 says differential pairs, length matching, power budgets and simulation checks are absent, while baseline source and the guide demonstrate limited coupled routing, length/skew and current-budget functionality and the README describes antenna FDTD. Treat those blanket statements as stale, not as proof the limited functions are absent or as proof of full physical analysis. [18] [21] [21] [7]

Antenna FDTD, tuning, S11 and radiation estimates predate the baseline. Head adds a power-drift diagnostic: compare accepted power, outward flux and dielectric loss at the taper start and end; the largest change divided by final accepted power above **2%** marks radiation provisional. Balance and flux errors over **10%** also mark it provisional. The radiation implementation:82–97 expressly calls drift a sensitivity check, not an efficiency-error bound. PR #92 says the field solution and existing efficiency values are unchanged, and reports 20 tests and nine BLE replays; I did not reproduce these. Idealized outer copper, omitted inner copper, component loading and enclosure, grid connectivity and finite decay remain material model limitations. [24] [24] [9] [6]

**Reproducibility.** The pinned CI workflow:88–98 uses a committed lockfile and Rust **1.100.1**; Linux runs workspace tests and an optimized app profile. macOS is scheduled/on demand, and the Windows UI workflow:1–8 is manually dispatched, not an automatic full Windows matrix. PR #90 reports **1,702 passed and 30 ignored**, not 1,732 independent successes. The existing synthetic autorouting benchmark uses four layers, 100 deterministically selected nearby-pin nets and requires completion over 95% with no contested cells; it is not a broad benchmark of arbitrary dense products. Fabrication readback and some larger example tests are explicitly ignored unless requested. [59] [60] [27] [13] [25] [25] [6]

## Crate licensing and dependency boundaries

At head there are **19 crates under `crates/` plus `xtask`**, the same crate inventory as at baseline. The table lists each manifest's declared license and its **direct in-repository path dependencies**; it does not enumerate transitive third-party packages. Names in the dependency column omit the `copperweft-` prefix. The `view` entries marked dev are test dependencies. Each crate name links to its pinned manifest and line range.

| Crate | Declared license | Direct local dependencies |
|---|---|---|
| app | GPL-3.0-or-later | All 18 libraries [32] |
| autoroute | MIT OR Apache-2.0 | units, geom, model [33] |
| circuit | MIT OR Apache-2.0 | i18n, units, geom, model, rules [34] |
| drc | MIT OR Apache-2.0 | i18n, units, geom, model, rules [35] |
| edit | MIT OR Apache-2.0 | i18n, units, geom, model [36] |
| fab | MIT OR Apache-2.0 | units, geom, model [37] |
| geom | MIT OR Apache-2.0 | units [38] |
| i18n | MIT OR Apache-2.0 | None [39] |
| io-kicad | MIT OR Apache-2.0 | i18n, units, geom, model [40] |
| library | MIT OR Apache-2.0 | i18n, units, geom, model, io-kicad [41] |
| model | MIT OR Apache-2.0 | i18n, units, geom [42] |
| place | MIT OR Apache-2.0 | units, geom, model [43] |
| project | MIT OR Apache-2.0 | i18n, geom, model, circuit, rules, units [44] |
| render | MIT OR Apache-2.0 | units, geom, model, circuit, edit, view [45] |
| rules | MIT OR Apache-2.0 | i18n, units, model [46] |
| solid | MIT OR Apache-2.0 | units, geom, model, fab [47] |
| units | MIT OR Apache-2.0 | None [48] |
| view | MIT OR Apache-2.0 | i18n, units, geom, model, edit, drc (dev), rules (dev) [49] |
| zone | MIT OR Apache-2.0 | units, geom, model [50] |
| xtask | MIT OR Apache-2.0 | None [51] |

The direction matters: the GPL application consumes the permissive libraries, not vice versa. Static inspection of the manifests found no direct permissive-to-app edge; the xtask checker:186–215 also intends to follow normal dependencies transitively. Its own source says a GPL **dev dependency** is noted rather than made fatal. This is not a substitute for reviewing the complete resolved and target-specific dependency graph. [31] [31] [32]

The head LICENSING.md:31–62 identifies BSL-1.0 `clipper2-rust` in geometry, GUI dependencies and separately licensed embedded fonts. KiCad libraries are described as externally read/fetched under CC-BY-SA-4.0 with the KiCad exception; imported parts can be copied into a user's project, so their provenance and applicable terms need separate review. The delta adds a Noto Sans CJK JP test-font subset under **OFL-1.1**, embedded only in test binaries; its copyright and OFL notice must accompany applicable redistribution. Default GUI fonts have their own terms and are distinct from this test font. [38] [28] [29] [61]

For redistribution, retain applicable license texts, attribution and notices, and address GPL corresponding-source requirements for the application as applicable; choosing the MIT or Apache option for a standalone library does not make the linked application permissive. `deny.toml` is an allow-list and CI policy, not proof that this audit checked every resolved third-party license or the contents of release archives. Obtain a dependency/notice inventory for the actual target and distribution. [30] [62] [28]

## Synthesis

**Recommendation:** use the new import, visual and AI workflow as assisted engineering, not as an autonomous fabrication sign-off. The highest-value safeguards differ by risk: preserve separate project **and library backups** for recovery; compare original and imported connectivity, rules, cached/refilled copper and final Gerbers for interchange; and use independent SI/PI/thermal analysis, a detailed EM model and measurements for physical sign-off. A green DRC, a matching sampled count or a non-provisional FDTD flag is not a universal correctness guarantee. [6] [6] [6]

**Priority tests, not claimed results:**

1. On Windows, exercise both provider installers and paths containing spaces, cancellation/startup failure and a pre-existing guide file; verify the file is not overwritten and temporary files are cleaned. Test shared paths separately and do not assume network isolation. [15] [15]
2. Import the actual unavailable issue board and repeated-child, custom-rule, partial-via and mask/paste cases. Compare netlists, per-rule violations and unrouted items against the same KiCad version and options, then independently inspect refilled output. Treat the results as a hypothesis until run. [11] [10] [6]
3. Exercise quit, mixed-delete undo, AI revert after a manual edit, forced save interruption and attachment crash cleanup on disposable copies. Confirm that adjacent library changes are recovered separately. [23] [6] [6]
4. Sweep antenna pitch, padding and duration and compare against a trusted solver and measurement. In particular, the new unit test uses two individually balanced snapshots with **5%** power redistribution: a balance check alone can miss the late change. Also test split planes, via stubs and high-current plane/via paths that the geometric and width screens do not fully model. [24] [20] [6]

## References

1. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/branches/main
2. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/compare/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806...HEAD
3. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/git/ref/tags/v0.7.1
4. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/releases/tags/v0.7.1
5. *Comparing 3b146f32cbdb6fd0ed75cc75e2826c0b3a197806...b277da9462c5bd59667ff48e1299f17993e86502 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/compare/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806...b277da9462c5bd59667ff48e1299f17993e86502
6. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/README.md
7. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/README.md
8. *作業を失う操作に確認を入れ、AI に頼めない理由と現在の値を表示し、3D の放熱ビアの誤表示を修正 by tdaira · Pull Request #80 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/80
9. *Detect late changes in FDTD power and flag provisional radiation estimates by tdaira · Pull Request #92 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/92
10. *Support KiCad 10 project import by tdaira · Pull Request #86 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/86
11. *(Feature request) Support Kicad 10 project import · Issue #83 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/issues/83
12. *Linux でビルドして起動できる Nix の flake を追加 by kaznak · Pull Request #71 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/71
13. *Support per-component silkscreen positioning and compact vertical references by tdaira · Pull Request #90 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/90
14. *Reconcile KiCad project DRC with imported geometry and retain fabrication checks by tdaira · Pull Request #88 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/88
15. *Windows で AI に頼めるようにする by tdaira · Pull Request #81 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/81
16. *AI バーから指示ごとに参考資料を添付できるようにする by tdaira · Pull Request #84 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/84
17. *Improve wire and label readability in large schematic overviews by tdaira · Pull Request #87 · tdaira/copperweft · GitHub*. https://github.com/tdaira/copperweft/pull/87
18. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/DESIGN.md
19. *Ai Design*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/docs/AI_DESIGN.md
20. *Ai Design*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/docs/AI_DESIGN.md
21. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/signal.rs
22. *Kicad Import*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/tests/kicad_import.rs
23. *Losing Work*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/tests/losing_work.rs
24. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/fdtd/solver/radiation.rs
25. *Copperweft Autoroute*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-autoroute/tests/benchmark.rs
26. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/cli.rs
27. *Windows Ui*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/.github/workflows/windows-ui.yml
28. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/LICENSING.md
29. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/tests/fonts/README.md
30. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/deny.toml
31. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/xtask/src/main.rs
32. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/Cargo.toml
33. *Copperweft Autoroute*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-autoroute/Cargo.toml
34. *Copperweft Circuit*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-circuit/Cargo.toml
35. *Copperweft Drc*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-drc/Cargo.toml
36. *Copperweft Edit*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-edit/Cargo.toml
37. *Copperweft Fab*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-fab/Cargo.toml
38. *Copperweft Geom*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-geom/Cargo.toml
39. *Copperweft I18N*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-i18n/Cargo.toml
40. *Copperweft Io Kicad*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-io-kicad/Cargo.toml
41. *Copperweft Library*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-library/Cargo.toml
42. *Copperweft Model*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-model/Cargo.toml
43. *Copperweft Place*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-place/Cargo.toml
44. *Copperweft Project*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-project/Cargo.toml
45. *Copperweft Render*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-render/Cargo.toml
46. *Copperweft Rules*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-rules/Cargo.toml
47. *Copperweft Solid*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-solid/Cargo.toml
48. *Copperweft Units*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-units/Cargo.toml
49. *Copperweft View*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-view/Cargo.toml
50. *Copperweft Zone*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-zone/Cargo.toml
51. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/xtask/Cargo.toml
52. *Power Form*. https://raw.githubusercontent.com/tdaira/copperweft/3b146f32cbdb6fd0ed75cc75e2826c0b3a197806/crates/copperweft-app/src/power_form.rs
53. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/src/fdtd/solver.rs
54. *api.github.com*. https://api.github.com/repos/tdaira/copperweft
55. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/git/tags/96958dfd0d19bf71ec3552d4738b22e95ffed64d
56. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/releases
57. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/Cargo.toml
58. *api.github.com*. https://api.github.com/repos/tdaira/copperweft/git/trees/b277da9462c5bd59667ff48e1299f17993e86502?recursive=1
59. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/.github/workflows/ci.yml
60. *Rust Toolchain*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/rust-toolchain.toml
61. *Copperweft App*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/crates/copperweft-app/tests/fonts/OFL.txt
62. *raw.githubusercontent.com*. https://raw.githubusercontent.com/tdaira/copperweft/b277da9462c5bd59667ff48e1299f17993e86502/.github/workflows/deny.yml
