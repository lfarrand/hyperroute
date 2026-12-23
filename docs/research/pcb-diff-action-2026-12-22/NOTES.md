# pcb-diff-action source checks, 22 December 2026

We found gaps in our own board comparison. The action supplies a review pattern, not a comparison method to copy.
[Phase AP](../../PLAN.md#phase-ap-2026-12-22-board-comparison-and-route-review-items-321-to-323) adds items 321 to 323.
We compared the source with items 1 to 320.

## Sources and scope

Parallel CLI ran [this prompt](PROMPT.txt) on `ultra` as `trun_a9856c0370424028a15bcad147ae60d1`.
[REPORT.md](REPORT.md) is the reply as received. The prompt names neither this project nor its author.
We also used Parallel CLI `extract` on two KiCad source pages, two KiCad manuals and one CISA alert.

We read [pcb-diff-action v1.0.0](https://github.com/fabPlane/pcb-diff-action/tree/c1ab68751e61e4f124a24d04578c5f2fe28aa157) at
`c1ab68751e61e4f124a24d04578c5f2fe28aa157`. It has one commit, dated 16 December 2026, and uses Apache-2.0.
We read these files in full: `src/diff.ts`, `src/kicad-pcb.ts`, `src/board-pair.ts`, `src/snapshot.ts`, `src/types.ts`,
`src/action/main.ts`, `src/action/report.ts`, `action.yml`, the example workflow and the README.
We read only the names of the tests. We did not read `src/svg.ts`, `src/sexpr.ts`, `src/kicad-sch.ts` or `src/netlist.ts`.
We did not run the action. We copied no code, picture or board.

## What the action compares

These statements come from the source, not from a run.

| Subject | What the source does | Effect |
|---|---|---|
| Tracks | The identity is the points, the layer, the net and the width. An arc becomes 16 segments. | One track divided in two gives false additions and removals. |
| Vias | `parseVia` and `viaId` omit the layer span and the via type. | A change from a through via to a blind via is not visible. |
| Moved vias | Vias match within 0.001 mm, then to the nearest via on the net within 5 mm. | Two different vias can look like one moved via. |
| Zones | `parseZone` uses the outline when it exists. It reads the fill only when there is no outline. | A change in the filled copper alone is not visible. |
| Pads | The comparison omits the pad position and angle. | A pad that moves in its footprint is not visible. |
| Parts | A map uses the reference as its key. Moves below 0.05 mm and turns below 0.5 degrees count as unchanged. | Duplicate references become one part. Small moves are not visible. |
| Outline | The report compares only the size of the outline box. | A new cutout or notch is not visible. |
| Other data | Stackup, design rules, solder mask, locks and silkscreen are not compared. | The report can say "touched without design changes" after such a change. |

An unreadable board counts as a changed board. That is the safe result.

## The same test on our tools

We made one small board and 18 copies. Each copy has one change. We ran two tools at `e492333e`:

- `compute_board_diff` in [`tools/visual_report.py`](../../../tools/visual_report.py).
- `hyperroute --board-facts` (item 109). The binary came from an item 277 branch build at `996728c`. That pull request does not change `src/kicad_pcb.cpp`.

"Shown" means that the result differs from the result for the first board. Bold marks a miss that the text of the tool does not name.

| Change | `visual_report.py` | `--board-facts` |
|---|---|---|
| 1. One track divided in two, same copper | shown (false change) | shown |
| 2. Track end points exchanged, same copper | silent | shown |
| 3. Track width | shown | shown |
| 4. Via moved 0.1 mm | shown | shown |
| 5. Via span F.Cu-B.Cu to F.Cu-In1.Cu | shown | shown |
| 6. Arc with a different middle point | **missed** | shown |
| 7. Cut in a zone fill, same outline | **missed** | missed |
| 8. Zone outline | **missed** | shown |
| 9. Zone clearance | **missed** | shown |
| 10. Pad net from `A` to `GND` | **missed** | **missed** |
| 11. Pad size | **missed** | missed |
| 12. Pad moved in its footprint | **missed** | missed |
| 13. Copper drawn as a line on F.Cu | **missed** | **missed** |
| 14. Cutout in a footprint | **missed** | **missed** |
| 15. Outline changed in the same box | **missed** | shown |
| 16. Dielectric thickness | **missed** | **missed** |
| 17. Solder mask clearance | **missed** | **missed** |
| 18. Part moved 1 mm | **missed** | shown |

`visual_report.py` missed 13 of the 16 real changes. `--board-facts` missed 8.
The README already excludes cached fills, pad geometry and project settings from `--board-facts` (changes 7, 11 and 12).
Its text does not name the other missed changes. `visual_report.py` states that it shows segment, via, zone and connectivity deltas.
Thus changes 6, 7 and 8 are inside its stated scope.
The test calls the comparison without DRC files. A DRC file can expose some effects of changes 7 and 10.

## Claims that we checked

- **KiCad 10.0.9 has no board comparison command.** `kicad-cli pcb --help` on the PC lists `drc`, `export`, `import`, `render` and `upgrade` only.
- **The KiCad development branch has one.** [`command_pcb_diff.cpp`](https://docs.kicad.org/doxygen/command__pcb__diff_8cpp_source.html)
  describes "Diff two .kicad_pcb files and emit JSON, text, PNG, or SVG".
- **That command is not a complete referee.** [`pcb_differ.cpp`](https://docs.kicad.org/doxygen/pcb__differ_8cpp_source.html) compares zone outlines and filled areas.
  But `pcbDiffPropertyIsNoise` lists `Net` and `Pad Shape` as noise for a modified item. We read excerpts and did not run it.
- **The supply-chain incident is real.** The [CISA alert](https://www.cisa.gov/news-events/alerts/2025/03/18/supply-chain-compromise-third-party-github-action-cve-2025-30066)
  names `tj-actions/changed-files` (CVE-2025-30066) and `reviewdog/action-setup@v1` (CVE-2025-30154). It says nothing about pcb-diff-action.

We did not check the report's statements about KiRI, KiDiff, KiBot, KiCad-Diff, AllSpice, Altium and the other tools.
The report found no controlled study that measures how well reviewers find layout errors. We did not search for one ourselves.

## What became an item

### 321. Changes that a comparison does not show

The table above is the evidence. The item adds the missing copper and a line that names other differences.

### 322. One track divided in two

Change 1 is a false change. The item joins only tracks that make the same copper by exact integer geometry.

### 323. Pictures for a route change

The action uses one frame for the two boards and a crop for the changed area. `visual_report.py` already has both.
Our golden tests store a hash, so a failure does not show where the route changed.
The item makes the pictures in a manual workflow with a read-only token.

## What did not become an item

- **An image branch and a comment on the pull request.** They need a token with `contents: write` and the branch only grows. An artifact is sufficient.
- **The action itself.** It misses too many changes, and its workflow uses action tags that can move.
- **Via matches within 5 mm and the 0.05 mm limit.** They hide or change facts. Our comparison stays exact.
- **A hash record and an approval field.** Item 277 contains them.
- **The difference of one job in the editor.** Item 276 contains it.
- **Errors placed on purpose in the review-time study (item 285).** This is a useful idea, but it changes the time that the study measures. Lee can add it when the study starts.
- **The KiCad development command as a second referee.** KiCad 10.0.9 does not have it. Examine it again when a stable release supplies it.
- **A cloud review service.** The project needs none.
