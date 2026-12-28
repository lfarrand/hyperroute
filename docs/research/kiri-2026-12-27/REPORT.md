<!-- Parallel CLI 1.1.0 | trun_a9856c0370424028b1ea3c6a44478130 | processor ultra | 2026-12-27 -->
# KiRi Review for HyperRoute

## Executive Summary

- **Decision**: Use KiRi as a source of ideas, not as a qualified review engine. Its code does not prove deterministic offline review. [20] [4]
- **Source**: This report examines KiRi commit `21ff94c454d60d24b8a7561aafe64975eb57c8bb`, dated **2026-06-22**. The latest GitHub release is an older plugin release. [1] [2]
- **Version control**: KiRi requires Git. The separate `kidiff` tool also documents SVN and Fossil, but that does not give KiRi those interfaces. [4] [25]
- **Views**: KiRi uses a colored overlay for both schematics and boards. Separate blend, split, automatic flick, and swipe controls are not verified. [5] [5]
- **Sheets**: The hierarchy code finds repeated instances. The browser then selects sheets by file basename, which can collapse those instances. [10] [5]
- **Artifacts**: KiRi can reuse a revision directory without checking the tool version or the completeness of its files. A failed export can therefore look like an empty design. [4] [5]
- **KiCad 10.0.9**: KiCad released 10.0.9 on **2026-12-12**. This report cannot verify KiRi on that exact version. [24] [14]
- **History**: HyperRoute can add parent-aware review, change provenance, and review-status decisions. These add value beyond its planned two-revision pictures. [4] [4]
- **Test status**: This report did not run KiRi or HyperRoute. The timings and failures below are reports from other people, not new test results. [21]

## Scope and Evidence

**The source snapshot and the release are different items.** The GitHub commit record identifies commit `21ff94c454d60d24b8a7561aafe64975eb57c8bb`. Its commit date is 2026-06-22. The latest release record identifies version `1.0.0`, published on 2021-12-18. The release page calls it the initial KiCad plugin release and links it to commit `8d71502126fcafcfbcdcf93be911fa16493fa4df`. Do not treat the release as a package of the 2026 source. [1] [2] [22]

The KiRi license is MIT. The source tree pins separate repositories for `KiCad-Diff`, `plotkicadsch`, and `kicad_parser`. Their licenses need separate review. The exact pinned `KiCad-Diff` commit is `59c9f1b62ca44487c6a4b60f9661db506561c944`. [3] [23]

This report uses these labels:

- **Code**: A statement about the pinned source, not proof of a successful run.
- **Documentation**: A statement made by a project document.
- **Issue report**: An observation or claim from a reporter or maintainer.
- **Hypothesis**: A risk inferred from the code. A test must confirm it.
- **Test result**: A result from a named test. This report has no new run results.

The KiRi README describes visual review of Git revisions. It says that KiRi supports KiCad 5 and later. This broad statement is not a test record for every KiCad version, file, operating system, or board. [35] [35]

## From Revisions to Browser

**KiRi builds images from Git revisions, then lets the browser select two images.** The main script finds a project and checks that it is in a Git work tree. It selects revisions, exports files, makes SVG artifacts, builds HTML, and starts a server unless options prevent it. It can also make an archive. [4] [4]

The default history uses `git log` with paths for the current schematic, its sheets, and the board. `--all` includes other commits. The user can set oldest and newest limits, a last-N limit, or a two-revision range with `-g`. KiRi normally adds `_local_` when its tracked-file change check finds work-tree changes. It stops when it finds fewer than two entries. [4] [4] [4]

| Case | Code or documentation evidence | Limit for review |
|---|---|---|
| Git | KiRi checks for a Git work tree and uses Git commands. | Git is the verified KiRi interface. |
| SVN and Fossil | The standalone KiCad-Diff README lists both. | KiRi itself rejects a project outside a Git work tree. Do not claim end-to-end SVN or Fossil support. |
| Merge parents | KiRi selects a list with `git log`; the shown command has no explicit parent choice. | A neighboring list entry is not necessarily a merge parent. The user must choose the intended parent explicitly for a reliable review. |
| Renames | The history filter uses project paths found from the current project. | The code does not establish complete rename-following history. A rename can need a separate mapping or explicit revisions. Test it. |
| Dirty files | The code uses `git diff --quiet` on selected files. It copies local files for `_local_`. | This check does not establish detection of staged-only or untracked files. The copy uses `*`, so hidden files also need a test. |
| Missing files | A missing project file causes a loop iteration to skip. The browser hides a missing image. | A blank or hidden image is not proof that a revision has no content. Show a distinct error. |

These are source-level limits, not results from a new test. See the revision selection, local change check, and artifact loop. [4] [4] [4] [4] [5]

For a commit, KiRi uses `git archive` to extract files. It also attempts Git LFS smudge on matching entries. A successful offline LFS reconstruction is not established. The browser receives generated HTML, JavaScript, metadata, and SVG files. The Python server supplies these files over HTTP. The local server does not by itself make all browser assets local. [4] [4] [33]

### Roles of the named tools

| Tool | Role in the examined path |
|---|---|
| `plotgitpcb` | No invocation appears in the examined KiRi main script. Its name is not evidence that KiRi uses it. |
| `kidiff` | KiRi calls the KiCad-Diff tool to plot board layers. The pinned tool uses Python and the KiCad `pcbnew` API. KiRi disables the separate `kidiff` web server. |
| `plotkicadsch` / `plotgitsch` | These tools serve the legacy schematic path. `plotkicadsch` plots sheets; `plotgitsch` compares Git schematic revisions. KiRi intercepts its SVG output. |
| `kicad-cli` | KiRi uses it to plot modern schematic SVGs. The `-k` KiRi option selects its board-layer path. That path calls the CLI for individual layers. |
| ImageMagick | The installer includes it. A 2021 issue reports an ImageMagick comparison window. This does not prove it is the normal image engine in the pinned path. |
| `rsvg-convert` | The installer includes the package that provides it. This report cannot verify a direct call in the examined main path. |
| Bash | The main `kiri` program coordinates selection, export, and HTML generation. |
| Python | Python runs the local server, hierarchy helpers, and parts of `kidiff`. The board plotter calls `pcbnew`. |
| JavaScript | The browser code selects revisions, sheets, and layers, and changes the SVG display. It does not create the source plots. |

The schematic code, board code, and legacy wrapper show these calls. In the pinned `kidiff`, `-k` means keep going and `-n` selects numeric layer names. They do not mean the same things as KiRi's own options. [4] [4] [4] [11] [30] [32] [31] [34]

The source comment says that KiCad-Diff is faster. The code path shown for CLI output requires the selection flag. Do not assume that a missing `kidiff` causes a successful automatic fallback. Test that condition. [4] [4]

## Views and Comparisons

**The two principal views use the same overlay mechanism.** KiRi has a schematic view and a board view. The browser code puts two SVG images in one SVG viewport. It applies color filters and has controls to hide either revision. This is an onion-skin-like overlay, even though the functions named `show_onion` and `show_slide` are empty. [5] [5] [5]

| Requested view or control | Evidence for the pinned KiRi source |
|---|---|
| Onion skin | **Yes, as a fixed colored overlay.** Both revision images share a viewport. Do not infer a separate mode from the empty function name. |
| Blend | **Fixed blend:** the overlay uses color and alpha filters. An adjustable blend control is not verified. |
| Split | A separate side-by-side split view is not verified in KiRi. Standalone `kidiff` documentation is not proof of a KiRi control. |
| Flick | The user can hide and show either revision. An automatic or timed flick mode is not verified. |
| Swipe | A draggable divider or wipe control is not verified. The named slide function is empty. |
| Layer selection | The board view builds a layer list from both revisions and uses layer IDs. It selects one layer at a time. |
| Sheet selection | The schematic view builds a page list from both revisions. It selects one page at a time. |
| Zoom and pan | Both overlay images share one pan-and-zoom viewport. This keeps the overlay together. It is not evidence of two separate synchronized panes. |

The sheet selection code and layer selection code show separate lists. The SVG code shows one shared viewport. [5] [5] [5] [5]

### Hierarchy and semantic comparisons

**Repeated sheet instances are a review risk.** The hierarchy walker records a file name, path, instance name, and hierarchy. The maintainer showed output with the same sheet under phases A, B, and C. The browser list takes the first field, the file basename, and removes duplicates. The CLI plot path also renames output to that basename. Thus, distinct instances can share one selection or output name. This is a code-based collision risk, not a new runtime result. [6] [10] [5] [4]

An issue report describes a project with five hierarchical sheets where only three appeared. It also reports missing board layers. The report does not prove that every current project fails in this way. [26]

| Comparison | Finding |
|---|---|
| Visible text | A plot can show text as graphics. This does not prove that the viewer can search or compare the text as data. An issue asks for text search; the reply points to the SVG files. |
| Other text files | KiRi creates a text-change icon for a commit. This is not a verified text-diff view. |
| BOM | A BOM comparison is not verified in KiRi. An open issue requests it. |
| Netlist | A semantic netlist comparison is not verified in KiRi. A picture cannot prove unchanged connectivity. |
| Properties | A semantic property comparison is not verified in KiRi. The separate KiCad-Diff README shows an attributes view, but KiRi calls it for board plots. Do not transfer the separate UI claim to KiRi. |

See text-search issue 134, BOM issue 144, and the standalone KiCad-Diff README. [8] [4] [9] [25] [4]

## Artifacts and Compatibility

**The artifact directory is a reuse mechanism, not a complete validity proof.** KiRi uses abbreviated commit IDs as directory names. Under each directory, `_KIRI_/sch` holds schematic SVGs and `_KIRI_/pcb` holds board SVGs. Metadata includes `sch_sheets`, `pcb_layers`, and `pro_infos`. The browser forms image paths from the selected revision and page or layer. [4] [4] [4] [5]

The generation loop skips a revision when its output directory already exists. It does not show a complete input manifest or a success marker in that check. **Hypothesis:** an incomplete directory, changed plotting option, changed library, or changed KiCad version can leave stale output. KiRi removes `_local_` at the start of a run. `-r` removes the full output folder. `--skip-cache` concerns a legacy schematic `-cache.lib`; it is not the artifact-cache switch. [4] [4] [4]

The browser appends a supplied revision ID as `?t=` to image URLs. The page and layer paths pass revision IDs to that function. **Hypothesis:** `_local_` can have the same browser URL after a later run, so a browser cache can retain an old local image. Verify this with a fresh browser profile and repeated local changes. [5] [5]

**Offline use is not established.** The checked-in HTML template loads jQuery, Bootstrap, and other assets from remote hosts. It also loads the SVG pan-and-zoom library from a remote host. A user reported external browser requests. A local HTTP server or archive alone does not prove the viewer works without network access. [20] [20] [28]

| KiCad version | Evidence | Decision |
|---|---|---|
| 8 | An issue reported blank board plots. The maintainer reported a KiCad-Diff fix in April 2024. | Treat as partial historical evidence, not qualification of every 8.x build. |
| 9 | A reporter found blank plots with 9.0.1. The reporter later said the maintainer's fix worked. | This is a reported fix for that case, not proof for all projects. |
| 10 | An issue reports blank images, a version mismatch in one container, and a case with a good schematic but an empty board view. The maintainer later updated the code to ignore assertions. | The issue evidence is mixed. Do not treat the update as complete qualification. |
| 10.0.9 | KiCad announced the release on 2026-12-12. | No KiRi test for this exact patch is verified here. Test the exact binary and libraries HyperRoute will ship. |

See issue 112, issue 132, issue 142, and the KiCad 10.0.9 release notice. [27] [13] [13] [14] [14] [14] [24]

## Scale, Tests, and Adoption

**There is some performance evidence, but it does not set a HyperRoute limit.** In November 2023, the KiRi author reported **12.2 seconds** for two commits and a 22-layer board. The command used a Dell XPS with an i9 and forced `kicad-cli`. It removed prior output and did not open the browser. The report does not give enough detail to reproduce the measurement here. It is not a KiCad 10.0.9 result. [21]

The source calculates the number of possible pairs as `n × (n − 1) / 2`. It has nested revision loops, but it also skips existing output directories. Thus, the pair count is not a measured plot count or a runtime formula. A separate issue reports an SVG cut off at an A4 page boundary. Another user reported a hang with nested schematics. Neither report establishes a general size limit. [4] [29]

### Proposed acceptance tests

These are **proposed HyperRoute tests**, not measured results. Use a fixed KiCad 10.0.9 binary, libraries, fonts, and configuration. Record the exact inputs and tool versions with every result.

| Test | Input and pass condition |
|---|---|
| Offline | Block all network access before generation and review. A fresh browser profile loads every required asset and makes zero external requests. Missing LFS content gives an error. |
| Reproducibility | Generate twice in clean workspaces with the same inputs. Compare the manifest and normalized SVG content. Explain any expected metadata difference. Compare raster output only with a fixed renderer. |
| History | Test 2, 25, and 250 revisions. Include a merge with two different parents, a branch, a rename, a deletion, and a re-addition. Each selected parent and file identity must match the fixture. |
| Dirty state | Test unstaged, staged-only, untracked, deleted, and renamed files. Show each state explicitly. Never call a work tree clean when an in-scope change is not in the snapshot. |
| Sheets | Use three instances of one child sheet, with different instance-specific references. Add nested sheets and two files with the same basename. Each instance has a distinct identity and correct plot. |
| Board | Test inner copper, edge cuts, vias, zones, text, and geometry outside the drawing sheet. Confirm the entire board bounds and every requested layer. |
| Semantic data | Change a net, a component property, and a BOM part number without an obvious shape change. The result must show each change or explicitly say that semantic comparison is unavailable. |
| Failure and cache | Interrupt export, remove an SVG, change a font, tool, option, or external library, and regenerate. An incomplete result must never become a cache hit. |
| Review state | Move a review anchor, revert a route, and change a reviewed region later. Preserve the old decision and mark the affected decision for review again. |

Set initial **policy limits**, not performance claims: at most **250 revisions** and **2 GB** of generated data per job. Stop a job after **5 minutes** unless a reviewer approves a larger budget. Record the stop reason and all incomplete artifacts. Measure cold and warm generation time, peak memory, disk use, and first-view time before changing these limits.

Stop the review, rather than show success, if any required input is absent, an export fails, an expected image is blank, or a sheet identity is ambiguous. Stop if the selected merge parent is unknown. Stop if the manifest does not match the actual inputs. A reviewer can then correct the input or choose a smaller, explicit scope.

### License limits

**Do not copy KiRi code for this implementation.** Use the observations in this report as requirements for an independent design. KiRi and the pinned KiCad-Diff and parser have MIT license files. MIT permits reuse subject to its notice conditions, but that permission does not change the no-copy instruction for this task. [3] [15] [17]

The pinned `plotkicadsch` repository needs extra review. Its LICENSE.md has three-clause BSD-style terms. Its package metadata says ISC. Its `COPYING` file contains GPL version 2. This report cannot resolve which terms apply to every file or distribution. Obtain a license review before bundling it. [16] [30] [18]

HyperRoute's stated license is AGPL-3.0-or-later. Distribution and modified network use have source-code obligations under the applicable license terms. Review bundled libraries and assets separately. Ask counsel about the actual distribution and integration. The AGPL text describes the remote-interaction requirement for modified versions. [19]

## Synthesis

**Build the history layer independently.** Keep HyperRoute's planned overlays, sheet plots, route pictures, review anchors, and live view. Add decisions that require more than two pictures:

1. **Select the right change.** Show the revision graph, both parents of a merge, and the selected comparison base. A reviewer can decide which branch introduced a route. A commit order alone cannot prove causation. [4]
2. **Find a change interval.** Let the reviewer keep one baseline and step through later revisions. Mark the first observed revision with a changed route. If the route changes and later returns, retain both events. Do not use a binary search unless the tested condition is monotonic.
3. **Decide whether approval still applies.** Tie each review anchor to a revision, object identity, region, and reviewer decision. If a later route touches the region, show that the prior decision needs review. Preserve the old decision as history.
4. **Find reversals and repeated edits.** Show when a route was added, removed, restored, or changed again. Let the reviewer decide whether a change is an intentional revert or unfinished work. The tool must not make that decision from geometry alone.
5. **Compare design data.** Add explicit net, property, and BOM comparisons only when reliable data is available. If it is not available, say so. A visual match is not proof of electrical equivalence. The BOM request gives a concrete case: a reference can be reused for a different part. [9]

For artifact identity, use a manifest that covers full revision IDs, selected parent, file contents, sheet instance paths, tool versions, fonts, libraries, and plot options. Store success or failure for each required artifact. Publish a result only after all required artifacts pass validation. Use local, pinned browser assets and test with no network. These controls address completeness, reproducibility, and offline operation separately. KiRi's directory check and remote assets do not establish those properties. [4] [20]

**Release condition:** Do not approve this feature for production review until the proposed tests pass on the actual 10.0.9 package. If the team cannot meet the time or storage policy, reduce the revision scope and show the limit. Do not replace missing evidence with an empty picture.

## References

1. *api.github.com*. https://api.github.com/repos/leoheck/kiri/commits/main
2. *api.github.com*. https://api.github.com/repos/leoheck/kiri/releases/latest
3. *kiri/LICENSE at main · leoheck/kiri · GitHub*. https://github.com/leoheck/kiri/blob/main/LICENSE
4. *raw.githubusercontent.com*. https://raw.githubusercontent.com/leoheck/kiri/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kiri
5. *raw.githubusercontent.com*. https://raw.githubusercontent.com/leoheck/kiri/21ff94c454d60d24b8a7561aafe64975eb57c8bb/assets/kiri.js
6. *Find Kicad6 Sch Hier*. https://raw.githubusercontent.com/leoheck/kiri/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/find_kicad6_sch_hier
7. *Kicad6 Sheet Instances*. https://raw.githubusercontent.com/leoheck/kiri/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kicad6_sheet_instances.py
8. *Text search ability within schematics/layouts · Issue #134 · leoheck/kiri · GitHub*. https://github.com/leoheck/kiri/issues/134
9. *Feature request: BOM diff? · Issue #144 · leoheck/kiri · GitHub*. https://github.com/leoheck/kiri/issues/144
10. *Hierarchical Schematic Sheets · Issue #108 · leoheck/kiri · GitHub*. https://github.com/leoheck/kiri/issues/108
11. *Kicad Diff*. https://raw.githubusercontent.com/leoheck/KiCad-Diff/59c9f1b62ca44487c6a4b60f9661db506561c944/kidiff/kidiff.py
12. *Plot Kicad Pcb*. https://raw.githubusercontent.com/leoheck/KiCad-Diff/59c9f1b62ca44487c6a4b60f9661db506561c944/kidiff/plot_kicad_pcb.py
13. *pcb plots not available with KiCad 9.0.1 · Issue #132 · leoheck/kiri · GitHub*. https://github.com/leoheck/kiri/issues/132
14. *Request for KiCad v10 support · Issue #142 · leoheck/kiri · GitHub*. https://github.com/leoheck/kiri/issues/142
15. *Kicad Diff*. https://raw.githubusercontent.com/leoheck/KiCad-Diff/59c9f1b62ca44487c6a4b60f9661db506561c944/LICENSE
16. *raw.githubusercontent.com*. https://raw.githubusercontent.com/jnavila/plotkicadsch/e5f94e479a620f9b86df82c023a1b9dec8e6a695/LICENSE.md
17. *Kicad Parser*. https://raw.githubusercontent.com/leoheck/kicad_parser/406ade4abc37af634d674c9b419cd6d4e2e5a93e/LICENSE
18. *raw.githubusercontent.com*. https://raw.githubusercontent.com/jnavila/plotkicadsch/e5f94e479a620f9b86df82c023a1b9dec8e6a695/COPYING
19. *GNU Affero General Public License - GNU Project - Free Software Foundation*. https://www.gnu.org/licenses/agpl-3.0.en.html
20. *raw.githubusercontent.com*. https://raw.githubusercontent.com/leoheck/kiri/21ff94c454d60d24b8a7561aafe64975eb57c8bb/assets/index.html
21. *(FEATURE) KiRi integration · Issue #391 · INTI-CMNB/KiBot · GitHub*. https://github.com/INTI-CMNB/KiBot/issues/391
22. *Releases · leoheck/kiri · GitHub*. https://github.com/leoheck/kiri/releases
23. *api.github.com*. https://api.github.com/repos/leoheck/kiri/git/trees/main?recursive=1
24. *KiCad 10.0.9 Release*. https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release
25. *Kicad Diff*. https://raw.githubusercontent.com/leoheck/KiCad-Diff/59c9f1b62ca44487c6a4b60f9661db506561c944/README.md
26. *Not showing all pages and no layout · Issue #115 · leoheck/kiri · GitHub*. https://github.com/leoheck/kiri/issues/115
27. *Unable to view schematic or layout diff · Issue #112 · leoheck/kiri · GitHub*. https://github.com/leoheck/kiri/issues/112
28. *KiRI and KiDiff - External Plugins - KiCad.info Forums*. https://forum.kicad.info/t/kiri-and-kidiff/65987
29. *Workaround for Plotting Schematics on Kicad 6 with Plotgitsch · Issue #39 · leoheck/kiri · GitHub*. https://github.com/leoheck/kiri/issues/39
30. *raw.githubusercontent.com*. https://raw.githubusercontent.com/jnavila/plotkicadsch/e5f94e479a620f9b86df82c023a1b9dec8e6a695/plotkicadsch.opam
31. *Install Dependencies*. https://raw.githubusercontent.com/leoheck/kiri/21ff94c454d60d24b8a7561aafe64975eb57c8bb/install_dependencies.sh
32. *Git Imgdiff*. https://raw.githubusercontent.com/leoheck/kiri/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/git-imgdiff
33. *Kiri Server*. https://raw.githubusercontent.com/leoheck/kiri/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kiri-server
34. *Creation of SVG problem · Issue #31 · leoheck/kiri · GitHub*. https://github.com/leoheck/kiri/issues/31
35. *GitHub - leoheck/kiri: Kiri is a visual tool designed for reviewing schematics and layouts of KiCad projects that are version-controlled with Git. · GitHub*. https://github.com/leoheck/kiri
