# Independent review of open connections

## Prepare for the review

1. Use only this folder and the local KRT boards.
2. Do not read the router reports or the source ledgers.
3. Work alone until both reviewers return their files.
4. Make a private copy of `answers.csv`.
5. Put your name and the date in the file name.
6. Open [the list of cases](cases.md).

## Review each case

1. In KiCad 10.0.9, open the board in the PCB Editor.
   The file name is the board name with the suffix `.kicad_pcb`.
2. Find both pads at the specified coordinates.
3. Highlight the net.
4. Examine the escape path from each side to the rest of the net.
   The other endpoint identifies the open connection. It can be one of several pads on the net.
5. Examine all copper layers, the holes, the board edge and the restrictions on tracks and vias.
6. Ignore the routes of other nets and the copper pours.
   Keep the pads, fixed obstacles and keepouts in the analysis.
7. Use 0.20 mm for track width and clearance.
   Use a via diameter of 0.60 mm.
   The router adds 0.010 mm of clearance to static obstacles.

8. Identify a set of obstacles or rules that prevents a path.
   The removal of the set must permit a path. Each member must be necessary in that set.
9. Record all applicable class codes in the `classes` column for the case.
   Use a vertical bar between codes. Use each code only once.
10. In `evidence`, record the part, pad or rule, layer, location and reason for your decision.

    If you find a path, use `path` and describe the path.
    If the evidence is insufficient, use `uncertain` and specify the missing evidence.
    Use either code alone in `classes`.
11. Close the board without a change.

## Class codes

The enclosed side is the group of pads that cannot reach the rest of the net.
The enclosed side can be at either end.

| Code | Obstacle or rule |
|---|---|
| `board_edge` | Clearance at the outer board edge |
| `hole` | A hole, cutout or drill |
| `keepout` | A keepout for a track, via, mask or copper graphic |
| `layer_limit` | A restriction on a layer for a track or net |
| `other_part_pad` | A pad of a different part or fixed copper |
| `same_part_pad` | A different pad of a part on the enclosed side |
| `via_rule` | A restriction on the type, location or span of a via |

The board shows the physical geometry. It does not show the exact search grid or the router tree.
A path on the original board can use different rules.

## Return the review

1. Check that each of the 50 case numbers occurs once.
2. Check that each row has a decision and evidence.
3. Return the private CSV file to the coordinator.
4. Do not compare answers until the coordinator has both files.
