# Item 116. Foreign copper in the saved boards

19 December 2026. The check used native Windows, Clang 24, KiCad 10.0.9 and
the item 116 audit on base `345e8540`. The KiCad CLI and Python module both reported 10.0.9.
The eight demos came from that installation. The 21 KRT boards came from the base commit.

The eight demos have 6,204 intrusions on 16 zone layers. Only two KRT boards have
a power zone that the audit can check. Those two layers have no intrusions.
A zero in the **Layers** column means there was no qualifying zone layer.
A zero in the **Cuts** column means no single centre line crossed from boundary
to boundary. The check does not join a chain of tracks to detect a cut.
One via can count on more than one layer. These counts do not measure DRC violations.

| Suite | Saved board | Layers | Intrusions | Cuts |
|---|---|---:|---:|---:|
| Demo | ecc83-pp | 1 | 59 | 0 |
| Demo | interf_u | 1 | 365 | 0 |
| Demo | pic_programmer | 1 | 311 | 0 |
| Demo | StickHub | 5 | 1072 | 0 |
| Demo | multichannel_mixer-unrouted | 2 | 152 | 0 |
| Demo | complex_hierarchy | 1 | 328 | 0 |
| Demo | kit-dev-coldfire-xilinx_5213 | 3 | 1977 | 0 |
| Demo | video | 2 | 1940 | 0 |
| KRT | cap_chain | 0 | 0 | 0 |
| KRT | esp_prog | 0 | 0 | 0 |
| KRT | fb_t2q_fresh | 0 | 0 | 0 |
| KRT | fb_t2q_human | 0 | 0 | 0 |
| KRT | fb_t2q_pairs | 0 | 0 | 0 |
| KRT | fb_t2q_pairs2 | 0 | 0 | 0 |
| KRT | flat_hierarchy | 1 | 0 | 0 |
| KRT | glasgow_revC | 0 | 0 | 0 |
| KRT | haasoscope_pro_max_test | 0 | 0 | 0 |
| KRT | lvds_converter_dualclk | 0 | 0 | 0 |
| KRT | orangecrab_ext_pll | 0 | 0 | 0 |
| KRT | qfn_csi_underpad_diff | 0 | 0 | 0 |
| KRT | qfn_diffpair_escape | 0 | 0 | 0 |
| KRT | qfn_interior_pads | 0 | 0 | 0 |
| KRT | qfn_underpad_coupling | 0 | 0 | 0 |
| KRT | rp2350_fpga_eensy_prePlane | 0 | 0 | 0 |
| KRT | sonde_u | 1 | 0 | 0 |
| KRT | splitflap_driver | 0 | 0 | 0 |
| KRT | tigard | 0 | 0 | 0 |
| KRT | ulx3s | 0 | 0 | 0 |
| KRT | watchy | 0 | 0 | 0 |

## Checks

The Windows build used Clang 24.0.0, C++20, `-O0 -DNDEBUG` and `-ffp-contract=off`.
All 58 Catch2 cases passed with the filter
`[board_audit],[audit_report]~[cli],[thermal_dc],[kicad_pcb]`.
The seven cases with `[pour_intrusion]` passed 63 assertions.
The final executable for the saved board check reproduced all 29 rows byte for byte.

On a synthetic disconnected board, both `--net-current` and `--currents-file`
gave 0.14 mm² without the foreign track and zero with it. The CLI wrote JSON and HTML
and returned 2 for the one open connection. The DC result is a simulation.
There is no physical measurement for comparison.

## Repeat the check

Build [counts.cpp](counts.cpp) as C++20 with the project include folder and the
generated headers. Link it to the same `kr_core` library as the command line program.
Pass the paths from `tools/bench.py` (DEMOS), then the KRT board paths in file name
order. The program writes one JSON object per board in argument order.
[counts.json](counts.json) adds the suite, relative file name and Git blob ID
(`git hash-object --no-filters`) to each object. Compare the rows by file name.
For one board, use `--pcb-in` and `--audit-json`. Read `hygiene.pours`.

For the counts above, the check did not strip, route, import or refill any board.
It used no currents. The synthetic Catch2 cases check the DC comparison.
This record gives no evidence about routing speed, DRC, default session equality
or thread determinism.

## Independent check with KiCad 10.0.9

The [replay](replay.py) checks the Git blob ID of each board. It compares all
29 reports with [counts.json](counts.json). It uses the KiCad outline and the
effective copper shape of each track, arc and via on its layer. It splits each
centre line at the outline and cutouts. KiCad tests the midpoint of each part.
An interior part with both ends on a boundary sets the cut flag.

The [results](replay.txt) agree on all 18 zone layers, 6,204 intrusions,
offending nets and zero cuts. KiCad found five more contacts on StickHub with
the local clearance applied. The audit correctly excluded all five.
The length tolerance per layer is 0.000001 µm for straight tracks and 0.1 µm
when there are arcs. KiCad gives arc centres in whole nanometres. The largest
absolute difference was 0.073473 µm on StickHub F.Cu.

### Copper sections

For each example, the replay fills two copies with KiCad. It removes only the
foreign items that enter the selected outline from the first copy. It keeps all
items on the second copy. It sums the lengths of the filled intervals on a
vertical line at the specified X coordinate. This gives the local copper width
in that zone. It can include disconnected pieces.

| Board, zone, layer | X (mm) | Items removed | Width without (mm) | Width with (mm) |
|---|---:|---:|---:|---:|
| ecc83-pp, 0, B.Cu | 135 | 59 | 39.781765 | 23.215475 |
| StickHub, 4, B.Cu | 148.3 | 4 | 0.281428 | 0.281428 |
| Synthetic cutout, 0, F.Cu | 3 | 2 | 4 | 0 |

The DC simulation uses the outline, foreign copper masks and parallel paths.
It excludes clearance gaps. The test uses an assumed 1 A and the pad pairs
below. The result is the minimum section on the model path. Its location can
differ from the vertical line above.

| Board | Net | Pads | Without (mm²) | With (mm²) |
|---|---|---|---:|---:|
| ecc83-pp | GND | C1-2 to P3-2 | 0.297532360 | 0.297532360 |
| StickHub | +1V8 | C13-1 to C4-1 | 0.026359794 | 0.022210432 |
| Synthetic cutout | GND | J1-1 to J2-1 | 0.070000000 | 0 |

On the [synthetic board](cutout.kicad_pcb), the two 0.4 mm tracks split the
fill into three pieces. KiCad marks one as an island. Before and after the
refill, the audit counts two tracks, 8 mm inside and a cut. After removal of
the two tracks, one track stays inside the cutout and one touches only the
clearance band. The count is zero and the cut flag is clear.

At `5bae4e4c`, the 250 µm DC grid left a false path of 0.035538462 mm²
across the two cuts. Both cells next to a cut could contain copper samples.
The audit now requests at least three cells across the narrowest track or arc
that sets the cut flag. It uses the same grid for both solves. The solver
reports an error if the grid exceeds its limit. A separate 0.2 mm vertical
cut failed the regression test before the change. Vertical and diagonal cuts
and the grid limit now pass. This is a grid estimate. Neither the simulation
nor a KiCad refill supplies physical test data.

### Repeat the replay

Use the standalone program above and the Python interpreter from KiCad 10.0.9.
Run this command from the folder that contains this file. Supply the path to
the program, the installed demos folder and the repository's KRT folder.

```text
python replay.py COUNTS_EXE KICAD_DEMOS KRT
```

The replay copies both demo project files before KiCad loads the boards so
that it uses their rules. All changes stay in temporary copies.
The offline Catch2 build used only the board audit, thermal DC and KiCad PCB
test sources. The filter `[board_audit],[thermal_dc],[kicad_pcb]` passed
50 cases with 31,718 assertions. This includes 79 assertions in eight
`[pour_intrusion]` cases.

## Linux verification (20 December 2026)

Native WSL Ubuntu `ext4` with `clang++-18` (18.1.3), Release, `-DKR_WERROR=ON`
and `-DKR_COVERAGE=ON` passed all 60 Catch2 cases (32,046 assertions) across
`[board_audit],[audit_report],[thermal_dc],[kicad_pcb]~[via_spans]~[power_planes],[golden]`,
including nine `[pour_intrusion]` cases. `llvm-cov-18` reported 100% changed-line
C++ coverage (`323/323` instrumented lines).

Audit JSON and HTML outputs were byte-identical across `--threads 1`, `--threads 4`
and `--threads 8` on multi-zone boards (with and without foreign tracks, circular
arcs, vias and DC section comparison), `cutout.kicad_pcb`, `flat_hierarchy.kicad_pcb`
and `sonde_u.kicad_pcb`. Synthetic default routing `.ses` sessions (`crossing` and
`smd4`) were byte-identical against `origin/main` across 1, 4 and 8 threads.
