# Item 141. Check the pin audit on saved copper

On 19 December 2026, the offline check passed on Windows with GCC 16.2.0 and
KiCad 10.0.9. The check used the installed demos with their tracks in place.
It ran no router stage. These constraints are tests. They do not describe
the designers' requirements.

## What the files show

The Python check reads pad centres, track endpoints, layers, track lengths and
vias with `pcbnew`. It joins endpoints at the same position on the same layer.
A pad joins only the layers on which it has copper. All four nets are trees.
All contacts in these examples occur at endpoints. Use another check for
mid-segment contacts, arcs, zones or boards with more than two copper layers.

| Demo and net | Test order or hub | Saved geometry |
| --- | --- | --- |
| interf_u `/PC-AEN` | Tee from U2-1 to BUS1-42 and U9-N10 | The branch is at a via on bottom copper at (144.145, 128.270) mm. The source arm has 49.838154 mm of track. The load arms have 10.160000 and 50.582102 mm of track and one via each. |
| interf_u `/PC-A1` | BUS1-61, U3-2, U9-N4 | The first section has 44.450000 mm of track and two vias. The second has 51.852102 mm and one via. U3-2 is on the path. |
| multichannel_mixer `Net-(IC2B-IN-)` | IC2-6, R11-2, R13-2, C9-2, C10-2 | The path has 48.456349 mm of track, no vias and three zero-length stubs. |
| pic_programmer `Net-(Q2-C)` | Star at R18-1 | Separate tracks go to R9-1, R17-1 and Q2-1. They measure 21.045256, 3.810000 and 9.662574 mm. There are no vias. |

## What the model estimates

The test exports the same copper to DSN. The C++ driver reads the fixed tracks
and vias, binds the constraints and runs the final pin audit. The plan contains
one stage to meet the schema. The driver does not execute it.

The audit reports stub lengths and delays. It does not report junction coordinates
or planar lengths. The check compares the junction through the separate arm lengths,
pin order and all pair delays. It also checks the planar length implied by each
delay after it removes the estimated via delay. These two comparisons use the
same delay model.

The test assumes 1.6 mm per through via. The FR4 delay in ps is
`(track_mm * sqrt(3.25) + via_count * 1.6 * sqrt(4.20)) / 0.299792458`.
The tee stubs are 11.760000 and 52.182102 mm with the barrels.
The estimated delay between its loads is 387.142598 ps. The estimate excludes
package delay. No physical delay or barrel length was measured.

All 22 pairs agreed within 0.01 ps and 0.001 mm. All nine stubs agreed within
0.001 mm. The test sets each delay window to the independent estimate ±0.01 ps.
It sets the stub limits to 56 mm for the tee, 25 mm for the star and zero for
the two chains. It also checks wrong orders, a shared star arm, a tee at a pin,
shorter stub limits and a 0 to 1 ps window.

With `06f75f6d`, a chain from U2-1 through BUS1-42 to U9-N10 failed at the
inclusive 11.76 mm limit. Subtraction of two distances from U2-1 gave
11.760000000000005 mm. The audit now sums only the edges between the tap and
the load. It accepts 11.76 mm and rejects 11.759 mm.

## Repeat the check

Run these commands in PowerShell at the source root. Use MinGW GCC and Ninja.
Set `$build` to an external build directory. Verify that the CLI and the Python
module both report 10.0.9.

```powershell
$k = "C:/Program Files/KiCad/10.0"
$build = "D:/hr-build-pin-audit"
& "$k/bin/kicad-cli.exe" version
& "$k/bin/python.exe" -c "import pcbnew; print(pcbnew.GetBuildVersion())"
cmake -S . -B $build -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS_DEBUG=-O0 -DKR_BUILD_TESTS=OFF
cmake --build $build --target kr_core --parallel 2
g++ -std=c++20 -ffp-contract=off -Iinclude -Isrc "-I$build/generated" tests/pin_copper_audit.cpp "$build/libkr_core.a" -lws2_32 -o "$build/pin_copper_audit.exe"
& "$k/bin/python.exe" tests/pin_copper_replay.py "$k/share/kicad/demos" "$build/pin_copper_audit.exe"
```

The replay prints the input SHA-256 values and every path. The Windows files used here were

| Demo | SHA-256 |
| --- | --- |
| interf_u | `ffc26d2ec84c4a2109b2912e6d1631e23f29e9712fd76db35cc11a634c7ce8c8` |
| multichannel_mixer | `6e89432d585d6870372c721c0babab2926815e4226de88a2b5d582bb75952854` |
| pic_programmer | `aba03b4359e8bf162fe00b27b0d3394f2141acfbd3d43d9cf8e05bf0845d9bd5` |

This check gives no result for ordered routing, KiCad DRC or unchanged sessions.
The live gates in [item 141](../docs/PLAN.md#141-pin-pair-topology-and-delay-constraints-fly-by-t-and-star) remain open.
