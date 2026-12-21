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

The initial rule scan at `644a7bc6` gave 28 notes for the cell and one for the controller.
The other two boards gave no notes. Each row below identifies one constraint that the harness did not pass to the router.
The numbers follow the order in each local manifest. KiCad checks the project rules again after import.

Item 67 covers the rule resolver. Its native support does not imply that the DSN interface can pass each condition.
Item 142 covers the check for creepage on routed copper. Item 143 covers independent checks at clearance limits.

Item 187 covers net class assignments. The cell uses a 2 mm base clearance for the HV class.
The original harness took the largest applicable floor, 8 mm, for that class. An air clearance does not prove a creepage distance.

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

## Results

KiCad 10.0.9 counted **3,316 of 3,950 connections** after import, with 634 open and zero new DRC errors.
The [private series](../../history/lee-boards/0001_2026-12-21_mps-private-boards_d02ed31.json) uses the four stripped boards.
The table compares the result with the copper in each source file. The stored counts include the original fills.
The BMS and the controller already had open connections. A difference in copper length alone cannot show a better route.

| Board | Routed | Open | Vias | Track mm | A* expansions | New DRC | Stored vias | Stored track mm | Stored open |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 13s-bms | 123/124 | 1 | 145 | 2,038.3 | 33,366,706 | 0 | 0 | 89.1 | 96 |
| MPS_Switching_Cell_Controller | 2,179/2,227 | 48 | 1,431 | 18,050.9 | 3,785,038,775 | 0 | 2,819 | 17,192.1 | 103 |
| MPS_Switching_Cell | 647/1,231 | 584 | 254 | 8,599.0 | 218,271,516 | 0 | 1,515 | 11,976.1 | 0 |
| FaradynePortCell | 367/368 | 1 | 205 | 1,902.5 | 65,572,712 | 0 | 1,197 | 1,506.5 | 0 |

### Why the cell lost 442 connections

The initial cell result at `644a7bc6` failed DRC at 1,089/1,231. It does not qualify for a record.
KiCad found 226 clearance errors for note 15 and 104 for note 14.
It also found 25 creepage errors for note 16 and three for note 20.

The harness at `d02ed312` accepts a group of positive selectors only if every alternative identifies a net or class.
It passes notes 15, 25 and 26 as net floors.
It applies the plated-object rules (13 and 14) to the board. The hole and copper minima are 0.30 and 0.25 mm respectively.

The 11 mm surface rule gives a conservative straight-line clearance on all layers.
This restriction can exclude legal paths around slots, between related nets and on inner layers.

The cell now has 23 notes. Four of them (16, 19, 20 and 23) identify conservative floors.
KiCad still checks the actual creepage distance. The other 19 cell notes and the controller note remain outside the DSN translation.

The harness passes the project hole distance of 0.250 mm on the cell and 0.254 mm on the controller.
KiCad checks the 0.5 mm rule for different nets. The final reports contain no new errors.
Items 67 and 142 cover more precise rule scope and surface paths.

### Open connections and plan items

The counts below use KiCad connectivity. The router explains pads. More than one pad can explain the same open connection.
A pour tag overlaps a cause. Do not add the tag count to the cause count.

| Board | Evidence after import | Plan items |
|---|---|---|
| BMS | One inferred fine-pitch conflict | 70, 128 for pad access |
| Controller | 46 congestion, one fine-pitch conflict, one final search with no blocker. Five opens involve stripped pour nets. | 81 and 82 for congestion, 70, 84 and 128 for escape, 94 for a clear path, 17 for pours |
| Cell | 60 connections lack a legal terminal. Another 439 have ambiguous endpoints. KiCad omitted 85 from its 499-entry list. At least 219 involve stripped pour nets. | 67 and 128 for floors and terminals, 127 and 183 for pad identity, 17 for pours |
| Port | KiCad found one open after import. The router reported 414/414. | 37 and 52 for pin identity and connectivity, 127 for the pad audit |

The cell report lists 674 pads without a terminal and one boxed-in pad (items 70 and 128).
These pad counts cannot assign a cause to the 524 indeterminate connections.
Item 95 covers the memory and search cost on the 12-layer boards.
Items 177 and 179 need independent loads and thermal evidence. These routes do not establish safe current capacity.

### Trial with pours kept

The harness removed the tracks and vias. It left the named nets to the pours and refilled both boards before each DRC comparison.
The denominator counts the open connections after the initial refill. It differs from the stripped denominator.
The first cell trial reached the 1,800 s router cutoff on pass five. The table uses only the completed rerun.

| Board | Nets left to pours | Routed | Open | Vias | Track mm | A* expansions | New DRC after refill |
|---|---:|---:|---:|---:|---:|---:|---:|
| Controller | 4 | 1,209/1,420 | 211 | 1,429 | 15,122.0 | 3,244,518,030 | 0 |
| Cell | 22 | 481/1,156 | 675 | 363 | 5,796.8 | 138,280,703 | 0 |
| Port | 10 | 180/238 | 58 | 192 | 1,261.0 | 37,098,876 | 0 |

| Board | Open connections after refill | Plan items |
|---|---|---|
| Controller | 169 left to pours, 36 congestion, two clear paths, one fine pitch, three unmatched | 17, 81, 82, 94, 128, 127 |
| Cell | 91 left to pours, 187 without terminals, 201 ambiguous, 176 unlisted, 12 unmatched, eight uncertain endpoints | 17, 67, 128, 127, 183 |
| Port | 42 left to pours, seven uncertain endpoints, six ambiguous, two unmatched, one KiCad-only | 17, 127, 183, 37, 52 |

Item 17 (`W5`) must check which pads actually connect after refill and add taps where necessary.
The trial left at least 302 opens on nets assigned to pours. The cell list is incomplete.
Item 116 covers foreign copper in pours. This trial did not qualify automatic planes.

## Synthetic controls

The [synthetic series](../../history/synthetic-mps/0001_2026-12-21_mps-widths-and-clearances_644a7bc.json) scored 2,392/2,610 with zero new DRC errors.
These demo variants give no evidence about the private boards.
All eight demo source files differed from the 10.0.8 pins. The generator used the installed 10.0.9 demos with `--unpinned`.

| Synthetic demo | Control | 1 mm width | 3 mm width | 2 mm clearance | Largest eligible gap, mm |
|---|---:|---:|---:|---:|---:|
| StickHub | 222/226 | 214/226 | 188/226 | — | 0.225 |
| StickHub with pours | 100/128 | 83/128 | 83/128 | — | 0.225 |
| complex_hierarchy | 112/112 | 112/112 | 112/112 | 112/112 | 4.713 |
| interf_u | 198/200 | 181/200 | 175/200 | — | 1.14 |
| pic_programmer | 125/125 | 125/125 | 125/125 | 125/125 | 3.4 |

No eligible two-pad net had 8 mm of copper clearance. The generator omitted all five 8 mm cases and three 2 mm cases.
The 17 cases comprise five controls, ten width variants and two clearance variants.

### Check after the merge

The harness at `0f377378` exported the same seven private inputs apart from the DSN path.
It changed the mask keepouts on the three synthetic StickHub inputs with pours.
With the same Release binary, all 17 synthetic cases kept their scores and zero new DRC errors.
The table shows the three changes in expansion count. The other 14 sessions and expansion counts matched.

| Synthetic StickHub with pours | Original expansions | Repeat expansions | Session comparison |
|---|---:|---:|---|
| Control | 953,219 | 933,487 | 36 vias and 293.1 mm on repeat, originally 38 vias and 287.7 mm |
| 1 mm width | 1,703,125 | 1,666,176 | Identical |
| 3 mm width | 742,463 | 733,479 | Identical |

## Reproduction and determinism

**PC in use.** Windows 11 Pro, AMD Ryzen 9 9950X3D2, 16 cores, 32 threads, 128 GB installed, High performance, ordinary pages.
The Release binary at `644a7bc658ed205617d84870bc72880c7f8d9dbe` used MinGW-w64 GCC 16.2.0 with `-O3 -DNDEBUG -ffp-contract=off`.
Its SHA-256 was `390d3e30851899f7a90758723cb0017800e65071c04c0f0175c76e359206d9fa`.
The synthetic run used the same revision. The private runs used harness `d02ed312e72e5884f869f3fc79418b75d2717f9f`.

Both KiCad tools reported 10.0.9. All recorded runs used four workers with the default scratch budget.
No recorded run reached a time limit. The times give no speed comparison.

Use scratch copies of the four projects in `lee-boards` and the three projects with pours in `pours`.
Use KiCad Python for the commands below. Keep the outputs outside the source folders.

```text
python tools/bench.py --router ROUTER --boards lee-boards --out stripped --explain-unrouted --route-timeout 3600 --timeout 14400 --json stripped.json -- --threads 4
python tools/bench.py --router ROUTER --boards pours --keep-pours --out refill --explain-unrouted --route-timeout 14400 --timeout 28800 --json refill.json -- --threads 4
python tools/rule_corpus.py synthetic-mps --stand-in --power-widths 1.0,3.0 --hv-clearances 2.0,8.0 --unpinned
python tools/bench.py --router ROUTER --boards synthetic-mps --out standin --route-timeout 1800 --json standin.json -- --threads 4
```

The one-thread replay used each stripped DSN, the same project options and the same session filename in a separate folder.
All four sessions matched byte for byte. Expansion counts and router connection counts also matched.

| Board | Session SHA-256 at one and four threads |
|---|---|
| 13s-bms | `04f06d1ccb2297b898167175bcf9b8e9d0923bf3088cd456b77d6908b1e91a0b` |
| MPS_Switching_Cell_Controller | `5aa1c49f789cec2de473abc9dbe441e56508d3c396a62f0c9df8b3cdee6d789a` |
| MPS_Switching_Cell | `d8111781abd7e30fed67e4c2e9a669197ba38648b98620db20c3a2718ed495fa` |
| FaradynePortCell | `a7ada062b2368002fd90e310dbd5ccb25bd68bbbf86030e11650645fa1ef429f` |
