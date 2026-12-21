# Item 5. Modular Power System boards, 21 December 2026

## Private inputs

Lee keeps the four projects outside HyperRoute on his PC (decision 1).
Only the summary tables and benchmark records belong in the repository.
The projects, exports, sessions, pad reports and KiCad reports stay on the PC.

| Board | Repository | Revision | Copper layers | Pours | Nets with pours |
|---|---|---|---:|---:|---:|
| `13s-bms` | `lfarrand/mps-soldier-pack` | `a30aaf270b84426924d6e23216c18c3acbe2776c` | 2 | 0 | 0 |
| `MPS_Switching_Cell_Controller` | `lfarrand/mps-switching-cell-controller` | `4e4bf324d6185934ce4e166266f9265f142c0b22` | 12 | 8 | 4 |
| `MPS_Switching_Cell` | `lfarrand/mps-switching-cell` | `86fd618bb6673b28028faebcb0580ebe27822d72` | 12 | 66 | 22 |
| `FaradynePortCell` | `lfarrand/mps-usbc-power-board` | `5a6c5b0b785ad19c306c037e89f0ce966a16736e` | 8 | 35 | 10 |

## Custom rules at intake

The initial DSN export at `644a7bc6` gave 28 notes for the switching cell and one for the controller.
The other two boards gave no notes. Each row below identifies one constraint that the harness did not pass to the router.
The numbers follow the order in each local manifest. KiCad checks the project rules again after import.

Item 67 covers the rule resolver. Its native support does not imply that the DSN interface can pass each condition.
Item 142 covers the check for creepage on routed copper. Item 143 covers independent checks at clearance limits.
Item 187 covers net class assignments. The cell uses a 2 mm base clearance for the HV class.
The harness took the largest applicable floor, 8 mm, for that class. An air clearance does not prove a creepage distance.

| Board | Note | Rule | Constraint | Plan items |
|---|---:|---|---|---|
| Cell | 1 | Trace Width and Spacing 2oz All Layers | `track_width` | 67 |
| Cell | 2 | Trace Width and Spacing 2oz All Layers | `clearance` | 67, 143 |
| Cell | 3 | Copper to Board Edge | `edge_clearance` | 67, 143 |
| Cell | 4 | Drill Hole Sizes | `hole_size` | 67 |
| Cell | 5 | Via Sizes Combined (filled & capped process) | `hole_size` | 67 |
| Cell | 6 | Via Sizes Combined (filled & capped process) | `via_diameter` | 67 |
| Cell | 7 | PTH and Non-Plated Hole Sizes | `hole_size` | 67 |
| Cell | 8 | Castellated Hole Size | `hole_size` | 67 |
| Cell | 9 | Hole to Hole Different Nets | `hole_to_hole` | 67, 143 |
| Cell | 10 | Via to Track Clearance | `hole_clearance` | 67, 143 |
| Cell | 11 | Pad to Pad and Track Clearances | `hole_to_hole` | 67, 143 |
| Cell | 12 | Pad to Pad and Track Clearances | `clearance` | 67, 143 |
| Cell | 13 | NPTH PTH to Track Clearance | `hole_clearance` | 67, 143 |
| Cell | 14 | NPTH PTH to Track Clearance | `clearance` | 67, 143 |
| Cell | 15 | Floating domain to control side | `clearance` | 67, 143 |
| Cell | 16 | Floating domain to control side creepage | `creepage` | 67, 142 |
| Cell | 17 | Isolation: floating domain to control side (rule area) | `clearance` | 67, 143 |
| Cell | 18 | Isolation: floating domain to control side (rule area) | `creepage` | 67, 142 |
| Cell | 19 | HV drain to control side creepage | `creepage` | 67, 142 |
| Cell | 20 | HV drain to floating domain creepage | `creepage` | 67, 142 |
| Cell | 21 | Floating domain to heatsink HV_GND creepage | `creepage` | 67, 142 |
| Cell | 22 | HV copper to board edge release gate | `edge_clearance` | 67, 143 |
| Cell | 23 | TO-247PLUS-4 package pin functional creepage | `creepage` | 67, 142 |
| Cell | 24 | J8 / J11 press-fit terminal 8.3 mm NPTH bolt hole | `hole_size` | 67 |
| Cell | 25 | Floating domain internal low-voltage clearance | `clearance` | 67, 143 |
| Cell | 26 | Floating domain 1 to floating domain 2 clearance | `clearance` | 67, 143 |
| Cell | 27 | Floating domain 1 to floating domain 2 creepage | `creepage` | 67, 142 |
| Cell | 28 | Edge-comb MOSFET lands at the board edge | `edge_clearance` | 67, 143 |
| Controller | 1 | holes of different nets | `hole_to_hole` | 67, 143 |
