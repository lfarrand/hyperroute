# KiRi and the review of design changes, 27 December 2026

**Decision.** Add one task. Trace a net or a sheet instance through a selected part of local Git history.
Show each change, including a change that a later commit reverses. Show where the evidence stops.
Use the HyperRoute readers and views. Do not install KiRi as a dependency.

Phase BO and item 554 are provisional. The steward will check both numbers against the concurrent MLCC Verilog-A work.
The base for this review is `00524c691c46a4eb3b4d6fb77eb1df4a150f9ace`. No router code changed.

## Evidence

Parallel CLI 1.1.0 used the [saved prompt](PROMPT.txt) with processor `ultra`.
Run `trun_a9856c0370424028b1ea3c6a44478130` produced the [report](REPORT.md).
The report has no local test results. The source checks and Windows tests below are independent of that report.

The remote HEAD and the local copy of [KiRi main](https://github.com/leoheck/kiri/tree/21ff94c454d60d24b8a7561aafe64975eb57c8bb)
both gave `21ff94c454d60d24b8a7561aafe64975eb57c8bb` (22 June 2026).
No tag points to that commit. Git gave `1.2.0-204-g21ff94c`.
The [tags](https://github.com/leoheck/kiri/tags) are `1.0.0`, `1.1.0` and `1.2.0`.
Tag `1.2.0` points to `e4870f1529a4b0876ad024fb3bb33d64775a3067` (18 February 2023).
The [GitHub releases](https://github.com/leoheck/kiri/releases) list had only `1.0.0` (18 December 2021).
Use the commit ID to reproduce these checks.

The [MIT licence](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/LICENSE)
names Leandro Heck, 2022. Its terms permit use with AGPL-3.0-or-later.
Keep the copyright and permission notices if you distribute copies or substantial portions.
The licence does not cover all third-party files. We copied no KiRi software or viewer assets.

| Component in the Git tree | Checked revision and terms |
|---|---|
| [KiCad-Diff](https://github.com/leoheck/KiCad-Diff/blob/59c9f1b62ca44487c6a4b60f9661db506561c944/LICENSE) | `59c9f1b62ca44487c6a4b60f9661db506561c944`, MIT. This is the fork in the Git tree. |
| [kicad_parser](https://github.com/leoheck/kicad_parser/blob/406ade4abc37af634d674c9b419cd6d4e2e5a93e/LICENSE) | `406ade4abc37af634d674c9b419cd6d4e2e5a93e`, MIT. It requires [sexp_parser](https://github.com/realthunder/sexp_parser/blob/a589906e42abee1a1b09caaf2a7bd5f2996923dc/LICENSE) at `a589906e42abee1a1b09caaf2a7bd5f2996923dc`, MIT. |
| [plotkicadsch](https://github.com/jnavila/plotkicadsch/tree/e5f94e479a620f9b86df82c023a1b9dec8e6a695) | `e5f94e479a620f9b86df82c023a1b9dec8e6a695`. `LICENSE.md` has three BSD clauses. The two OPAM files say ISC. `COPYING` specifies GPL version 2 only. Do not assume one licence for all files. Exclude this code. |

## From Git to the screen

1. The [Bash program](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kiri#L1158-L1403)
   gets the current branch and reads the Git log. The usual filter uses the board and schematic paths.
   The extra sheet list comes from the tree at HEAD. A change to a project rule alone can be absent.
   `--all` removes the path filter. The user can set the oldest and newest revisions, limit the count or select two revisions with `-g`.
   Log order does not establish a parent for each pair. The command does not follow renames or select a parent at a merge.
   [KiCad-Diff](https://github.com/leoheck/KiCad-Diff/blob/59c9f1b62ca44487c6a4b60f9661db506561c944/kidiff/kidiff.py#L86-L115)
   also detects SVN and Fossil. KiRi has no corresponding history selector.
2. The automatic local check uses `git diff --quiet` on named paths. It can miss staged-only changes and untracked files.
   KiRi can add `_local_` and copy the working files. For a commit, it [extracts a Git archive](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kiri#L1405-L1444)
   into a directory named with an abbreviated ID. Its Git LFS loop examines top-level entries.
   Do not assume that all nested files are present. The program can skip a revision with no project file.
3. For two modern schematics, [the export step](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kiri#L1823-L1994)
   uses `kicad-cli sch export svg` in black and white without a background.
   The legacy paths use `plotgitsch` or `plotkicadsch` for old `.sch` files.
   The graphical paths use `xdotool` or `cliclick`. The current path does not require these tools for the sheet export.
4. The [board step](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kiri#L1996-L2124)
   normally calls `kidiff -k -n --webserver-disable` for two revisions.
   Its [Python plotter](https://github.com/leoheck/KiCad-Diff/blob/59c9f1b62ca44487c6a4b60f9661db506561c944/kidiff/plot_kicad_pcb.py#L46-L190)
   uses KiCad's `pcbnew` and plots the edge and each layer. KiRi renames the files to `layer-NN.svg`.
   With `-k` on **KiRi**, it calls `kicad-cli pcb export svg` for each layer with `Edge.Cuts`.
   That branch tests the flag and CLI availability. A missing `kidiff` alone does not select it.
   We found no call to `plotgitpcb`. The installer lists ImageMagick. The `rsvg-convert` line in
   [the old SVG helper](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/plotgitsch_svg_tweaks#L44) is a comment.
   Neither tool makes the current overlay. KiRi can use `svgo` to reduce SVG size.
5. The program uses Git, Bash, Python 3, tar and command-line tools such as GNU sed, grep and rename.
   The [Windows instructions](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/INSTALL.md#L15-L42) specify WSL.
   A [Python HTTP server](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kiri-server#L117-L137)
   serves the files. The [HTML template](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/assets/index.html)
   refers to remote copies of jQuery, Mousetrap, Bootstrap, icons and svg-pan-zoom.
   A local server alone does not ensure operation without a network.

## What the reviewer can see

- The [JavaScript controls](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/assets/kiri.js#L36-L244)
  select two revisions and move through the list. Select the schematic or board, then one sheet or one layer.
  The layer inputs are radio buttons. The user can hide either revision and switch it on again.
- The [SVG view](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/assets/kiri.js#L1342-L1477)
  puts two images in one group. Fixed colour and alpha filters give an onion-skin view.
  One transform moves and scales both images. The code keeps separate pan and zoom values for the board and schematic.
  We found no two linked panes, adjustable blend, automatic flicker, split view or swipe divider.
  [The onion and slide functions](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/assets/kiri.js#L1259-L1289)
  contain only comments. The image error handler hides the parent of the failed image.
- Text on a plot can change. We found no side-by-side text, bill of materials (BOM), netlist or property comparison.
  [Text search](https://github.com/leoheck/kiri/issues/134) and [BOM comparison](https://github.com/leoheck/kiri/issues/144)
  are requests. A picture cannot establish electrical connectivity.

## Checks with KiCad 10.0.9

We used copies of the installed demos on Windows. Both `kicad-cli version` and `pcbnew.GetBuildVersion()` gave `10.0.9`.
We ran individual export commands and Python helpers. We did not run the complete Bash program, WSL or the browser.
The checks establish which files the tools wrote. They do not establish that the viewer displays the correct copper.

| Test | Result |
|---|---|
| `pic_programmer`, schematic CLI options from KiRi | Exit 0. The root and `pic_sockets` gave two SVG files. |
| Same board, PCB CLI options from KiRi, `Edge.Cuts,F.Cu` | Exit 0. One SVG file. The CLI warned that the default will change to `--mode-multi`. An exporter that needs a file name must specify `--mode-single`. |
| Same board, KiCad-Diff `plot_kicad_pcb.py -n` with KiCad Python | Exit 0. All 20 layer files had a closing SVG tag. This test omitted revision retrieval and the KiRi rename step. |
| `multichannel_mixer`, KiRi `kicad6_sheet_instances.py` | The first run failed with `NameError: name 'SexpParser' is not defined`. The nested Git submodule was absent. After recursive checkout, exit 0. The helper gave four different UUIDs for CH1 to CH4. |
| Same schematic, CLI export | Exit 0. One root plot and four different child plots. All four source paths end in `channel_strip.kicad_sch`. |

**Risk of a wrong sheet.** The [recursive reader](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/find_kicad6_sch_hier#L65-L91)
uses the file stem as the first field. The [rename loop](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kiri#L1871-L1896)
moves each plot from its instance name to that stem. The [sheet list](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/assets/kiri.js#L717-L768)
also uses the first field. We applied the name rule to the four helper rows. All four gave `channel_strip.svg`.
One plot can replace another. Use the complete sheet instance path. The file name and the leaf UUID alone are insufficient.

The [version table](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kiri#L1544-L1555)
recognises PCB formats for KiCad 8, 9 and 10. We did not run 8 or 9.
[Issue 132](https://github.com/leoheck/kiri/issues/132) describes blank PCB plots on 9.0.1 after an API removal.
The pinned plotter catches failure of `SetPlotInvisibleText`.
[Issue 142](https://github.com/leoheck/kiri/issues/142) reports blank images with an early version of KiCad 10.
The [maintainer's update](https://github.com/leoheck/kiri/issues/142#issuecomment-4766474930) and the pinned plotter
show that the code disables wx assertions. This does not certify KiRi for 10.0.9 or show that all plots fail.

## Reuse and long histories

The [generation loop](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kiri#L2195-L2348)
displays the number of unordered pairs. It visits ordered pairs of different IDs and skips a second ID if its directory exists.
For 100 distinct revisions this gives 4,950 possible pairs and 9,900 directory tests. These are counts from the loops.
They are not counts of SVG exports. The viewer combines per-revision images on demand.
Each extracted tree and each layer or sheet plot can add to disk usage.
[Issue 65](https://github.com/leoheck/kiri/issues/65) records an earlier problem with short IDs in large repositories.

The directory test does not check plot completeness, exporter version or options. An interrupted export can leave a directory
that suppresses the next export. The program [removes the local copy on each run](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/bin/kiri#L2693-L2708).
Use `--remove` to clear previous output. The `--skip-cache` option concerns a legacy symbol library.
It does not validate revision results. The browser reads sheet and layer lists with [synchronous requests](https://github.com/leoheck/kiri/blob/21ff94c454d60d24b8a7561aafe64975eb57c8bb/assets/kiri.js#L611-L625).
Large lists can delay interaction.

The [author reported 12.2 seconds](https://github.com/INTI-CMNB/KiBot/issues/391#issuecomment-1810149677)
on a Dell XPS i9 for two revisions of a 22-layer board in 2023. The command forced the CLI and cleared earlier output.
This is a third-party observation. We have no timing for long histories or large projects on KiCad 10.0.9.
We made no speed comparison.

## Check against HyperRoute items 1 to 553

We checked the 553 table entries and searched the item sections for history, Git, comparisons, review and revision controls.
We checked the relevant sections against the files at the base commit.
The [pcb-diff-action tests](../pcb-diff-action-2026-12-22/NOTES.md) already define how to compare two boards.
They also explain why a comparison must identify unsupported changes.

| Items | Existing or planned work | Decision |
|---|---|---|
| 52, 109, 198, 321, 322 | `tools/connectivity_diff.py` compares pad groups. Git text conversion gives board facts. Parity checks the board against the schematic. `tools/visual_report.py` compares copper and reports other changes. It recognises an exact track split. | Use these facts. Do not infer a net change from a pixel. |
| 277, 323, 398, 409, 410, 412 | `tools/route_pictures.py` compares two router builds on the same inputs. Review records cover rules. Design queries and `tools/interface_diff.py` cover objects and pins. `tools/review_anchors.py` checks a target against another revision and refuses ambiguous matches. | Keep the checks and decisions. A design history must read the committed design at each step. It need not build any past router. |
| 85, 378, 413, 523, 553 | `tools/visual_report.py` has Before, Overlay and After controls, layer controls and zoom. The local viewer links the BOM and board views. `src/live_view.cpp` records router progress. Item 553 replays negotiation passes. Item 523 covers browser access and keyboard controls. | Reuse the offline view. A router pass has no Git parent. Do not add a second viewer or separate tasks for blend and swipe. |
| 400, 419, 451, 453, 454 | These items cover sheet data, hierarchy, scenes, reuse and checks against KiCad plots. Item 454 tests repeated instances against the plot of the same revision. `tools/sheet_plot_compare.py` is absent at this base. | Keep the instance test in 454. Use that identity across revisions. |
| 415, 437, 438, 483, 516 | The editor has planned work for undo, markers after save, snapshot restore, three-way merge and concurrent edits. | Do not change the working tree or implement another restore or merge path. |

### A change that disappears between the end boards

We used `_comparison_board()` from `tests/python/test_visual_report.py` for A.
For B, we changed the width of the segment on net A from 0.20 mm to 0.10 mm. C was an exact copy of A.
We ran `tools/visual_report.py` with `--before`, `--pcb`, `--interactive-diff`, `--out` and `--json-summary` for each pair.

| Pair | Changed nets | Recorded change |
|---|---:|---|
| A to B | 1 | Segments on net A |
| B to C | 1 | Segments on net A |
| A to C | 0 | None |

All three answers are correct. Only the two adjacent comparisons show when the change occurred and when it was reversed.
This test used three files. It did not test a Git history reader.

### Recommendation

**Go with item 554.** Use one bounded first-parent path. This makes the comparison at a merge explicit and limits a path
of 100 commits to 99 adjacent comparisons. It does not identify the original author of a change on a side branch.
Use full object IDs, a complete input list and checked results. Keep missing objects and ambiguous matches visible.
Do not name a first change across a gap. Test a reversal, repeated sheets and invalid saved results before acceptance.

**Do not add more items.** The report suggests a full graph, approval checks and additional data comparisons.
The evidence supports a single path first. Item 412 covers decisions. No test here shows a separate need for a new BOM,
property or netlist comparison. Exclude SVN, Fossil, cloud publication and a KiRi runtime dependency.
