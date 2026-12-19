# Item 84. CPU connections on the synthetic 16-layer carrier

## Scope

The [first screen](../2026-12-17_gpu2-synthetic/README.md) checked escapes from all four sides of each array.
It stopped at the exits on the large carrier. That test remains in the experiment.

The new test uses the same board, 100 arrays, 10,000 pads and 5,000 two-pad nets.
Each array has 10 rows and 10 columns at a pitch of 0.8 mm.
The test limits each group of balls to one exit side and one signal layer.
Five signal layers carry horizontal tracks. The other five carry vertical tracks.
For horizontal tracks, the outer columns use the pad layer. The other balls use vias.
The CPU keeps the slot for each row or column. It sets the penalty for slot demand to zero in this test.
The separate layer assignment test does not select these layers.

The CPU connects 4,500 pairs of horizontal exits and 450 pairs of vertical exits with straight tracks.
The last 50 nets connect the first and last rows of arrays.
The CPU routes 25 nets along each outer edge. It puts the shortest path nearest the array.
The test rejects missing, extra or incompatible exits.

## Checks on 19 December 2026

The PC was in use. The checks used ordinary pages, Windows, MSVC 19.52.37032, and KiCad 10.0.9.
The source commit was `b254799dc155b05d7722d5e62bba897cc21dc49f`. The base was `345e8540`.
The [test output](checks.txt) gives the copper hashes and the connection counts.

- The CPU connected all 5,000 nets at 1 and 16 threads. The test used the reverse order of exits at 16 threads.
  Both runs gave the same copper hash. `copper_connected()` checked each net. `verify_routes()` found no clearance errors.
- A local copy of the unit test called `export_board()` from `experiments/gpu_bga/screen.cpp` on the 16-thread result.
  The export used the same rules as the paired boards. No production router ran.
- The KiCad DRC list stopped at 499 open connections on the bare board.
  The KiCad connectivity check counted all 5,000. The check without the Python module gave the same count.
  Both checks found zero opens after the addition of copper.
  The [final KiCad report](synthetic-16-carrier-after.drc.json) shows zero errors at error severity.
- A separate CPU unit test checked the two 300-net boards at 1 and 16 threads.
  Both copper hashes matched the first screen. KiCad found zero new errors and zero opens on both boards.

## Repeat the checks

Run the C++ tests with the filter `[gpu_bga_escape]`.
For the CPU and HIP comparison, use the [screen procedure](../2026-12-17_gpu2-synthetic/README.md#procedure).
If Clang cannot find the device libraries on Windows, set `HIP_DEVICE_LIB_PATH` to the
`lib/llvm/amdgcn/bitcode` directory in TheRock before the build.
The check writes the large board files with the prefix `synthetic-16-carrier-`.

The optional HIP target built. The connected carrier still needs a run on the RX 9070 XT.
Item 5 must supply the real boards. The full comparison needs exclusive Step M2 tests.
These checks give no speed result or decision on item 84.
