# Item 274. Coordinator instructions for the blind review

**26 December 2026. In progress.** Lee and a second reviewer must each supply 50 independent decisions and their reasons.
There are no decisions or scores yet.

## Keep the review independent

1. Give each reviewer a separate copy of the [review folder](review/README.md) only.
2. Give each reviewer local access to the board files in `bench/corpus/krt`.
   Keep the project files and license notices with the boards. Do not publish the boards.
3. Keep this page, the script, the ledgers and all router reports separate from the review.
4. Keep each response private until both reviewers finish.

The packet omits tool answers, source row numbers, obstacle names and group labels.
A reviewer with repository access can find the answers.
The reviewers must use only the packet and the boards.

## Reproduce the packet

Use the repository root at the commit that contains the sample.
The script needs Python 3 and a new output directory. It does not run KiCad or the router.

```sh
python3 bench/sweeps/2026-12-26_item274-blind-review/sample.py review-copy
python3 tests/python/test_blind_review.py
```

The [script](sample.py) checks SHA-256 for the two ledgers and the five KRT boards.
The board hashes come from [the corpus manifest](../../corpus/krt/PROVENANCE.json).
The script copies the instructions and generates the case list and the blank response sheet.
The test compares the packet bytes with the files in the repository.

## Population and exclusions

The [item 229 record](../2026-12-25_item229-bare-board-obstacles/results.json) for KiCad 10.0.9 has 794 open connections.
Only the 261 bare-board proofs have obstacle classes.
They refer to 244 distinct pairs of board and edge in the [item 227 ledger](../2026-12-22_item227-designer-copper/ledger.csv).

| Check in order | Connections left |
|---|---:|
| Count each board and edge once | 244 |
| Exclude 17 edges with two proofs each, to avoid a choice between answers | 227 |
| Exclude 14 edges with a track or via endpoint absent from the bare board | 213 |
| Exclude six edges with a pad number at more than one location on a part | 207 |

The script checks the net and proof pad against the specified edge.
It checks both pads on the original board and gives their centers in KiCad coordinates.

The edge is the item 229 reference to item 227. The two runs have different open totals.
A pad can occur on several edges of a net.
The second pad identifies the reference edge. It does not reproduce the router tree.

The proof rows contain two of the seven possible obstacle classes.
No row contains `keepout`, `hole`, `board_edge`, `via_rule` or `layer_limit`.
A review of these five classes needs new real proofs.
The sample covers each observed class alone and the combination of both.
It also covers all five boards and both values of `item227_cause`.
The designer path properties in `item227_classes` are separate from the causes.

## Fixed sample

The seed is `274`. Each rank is the SHA-256 of four UTF-8 fields with one LF between fields and no final LF.
The fields are seed, stage, board and decimal edge text. Board and edge text resolve ties.

1. Sort eligible connections by rank for stage `select`, lowest first.
2. Take the first connection for each obstacle class set, board and item 227 cause.
3. Count a connection once if it covers several groups.
4. Add the remaining connections in rank order to get 50.
5. Sort the 50 by rank for stage `display`.
6. Assign case numbers `R01` through `R50` in that order.

The sample gives coverage of the groups. It does not estimate accuracy for all open connections.

## After both reviews

1. Check for two different reviewers and exactly one decision with evidence per case per reviewer.
2. Preserve both original files before you open the tool answers.
3. Use the board, net and pad under review to find the unique proof in item 229.
4. Compare the complete set of class codes with `obstacle_classes`. Ignore the order of the codes.
5. Record each difference and its reason. Include differences between the reviewers.
6. File a correction or a plan item for each incorrect class.

For the 80% gate, this protocol counts a case only if both reviewers agree with the tool on the full set.
A path or an uncertain result does not count as agreement. Keep all 50 cases in the denominator.
Report each reviewer separately as well. If fewer than 40 cases agree, show only the evidence in the editor.
