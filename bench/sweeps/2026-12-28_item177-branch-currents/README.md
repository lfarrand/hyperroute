# Item 177. Independent branch currents, December 28, 2026

## Scope

This check does not qualify a board for current sizing.
Lee's PC ran the native board reader and the current model on the four private projects from item 5.
The table identifies the local revisions for this check. The PC was in use. We made no speed measurement.
The boards, reference table and detailed reports stay on the PC.

| Board | Revision | Tree branches | Unknown currents | Reference rows | Rows on the tree | Branches without a reference |
|---|---|---:|---:|---:|---:|---:|
| 13s-bms | `81034566547c238ea2e79258cc6a7dd2e2756685` | 124 | 123 | 0 | 0 | 124 |
| MPS_Switching_Cell_Controller | `72dc9b5124c7d7d2a3302b94dd53002679e66c8f` | 2359 | 1157 | 0 | 0 | 2359 |
| MPS_Switching_Cell | `38a36c0790861bd34c0eaa825c13ef27621631d6` | 1210 | 1121 | 4 | 2 | 1208 |
| FaradynePortCell | `3b291cb94e9dc6a5dac5fa4241f6bafcccaed458` | 370 | 321 | 0 | 0 | 370 |

## Method and results

The check at `55ea076f3` used `read_kicad_pcb_file`, `build_infer_circuit_from_kicad_pcb` and `compare_branch_currents`.
The model used the default tree and the part data in the board files.
Each pass used the same board. No independent override was available. Both passes gave the same result.

The cell project has a current budget. We selected the continuous input and boost cases with one source pad and one load pad.
We kept these four reference rows separate from the model. We excluded fault currents and cases that need a current split.
The SHA-256 of the private reference table was `acb955d7b500e10d56a4bf13eec3e13cfd0208590b196e656276fd1cc7021256`.

Two pad pairs did not form edges in the tree. The model had no current estimate for the other two pairs.
Thus, no row gave a numerical comparison. There is no distribution of ratios and no evidence of a safe bound.
The other projects did not supply complete reference tables. A normalized plane calculation, a design study or a device rating cannot establish each branch current.

## Shared feed

The first calculation at `ecf90654a` omitted loads without a current bound from the sum for a shared feed.
The correction marks the branch to each such IC or load connector and its feed on that net as unknown.
This change added four unknown branches on 13s-bms and two on the cell. The other counts did not change.
The synthetic test checks unequal taps, a zero DC load, an incomplete correction and the final currents for item 17.
It cannot qualify a private board.

## Data necessary for completion

Supply a fixed table for each of at least three board revisions.
Identify the operating conditions, net, two pads, current in amperes and source of each reference.
Include the return paths and zero loads. Supply any overrides separately.
Compare all branches again after each correction. Keep all board data and individual results on the PC.
