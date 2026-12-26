# Item 84. CPU and HIP checks on the connected synthetic carrier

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
The CPU routes 25 nets along the left edge and 25 along the right edge.
The test rejects missing, extra or incompatible exits.

## First CPU checks on 19 December 2026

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

## CPU and HIP checks on 19 December 2026

The [screen output](screen.txt) is from commit `0c76fcfb671a686569d293dea68534a793d5e932` on base `345e8540`.
The Windows PC was in use. The test used ordinary pages on the Ryzen 9 9950X3D2.
The Release build used MSVC 19.52.37032, TheRock AMD Clang 24.0.0git (`522f87a2`) and `KR_GPU2_SCREEN=ON`.
HIP selected device 1, the RX 9070 XT (`gfx1201`, driver 32.0.32031.5009).

The CPU and HIP runs used 1 and 16 CPU threads. In each HIP run, the GPU scored candidates.
The CPU checked every score, selected the escapes and connected the exits.
The separate score test checked 131,074 rows in four batches. All scores agreed.

| Synthetic test | Escape candidates | HIP escape batches | Layer scores per HIP run | HIP layer batches | Connected nets |
|---|---:|---:|---:|---:|---:|
| 8 layers, facing pairs | 24,360 | 1 | 7,200 | 3 | 300 |
| 16 layers, facing pairs | 21,960 | 1 | 19,200 | 4 | 300 |
| 16 layers, all four exit sides | 1,452,000 | 23 | 320,000 | 8 | Exits only |
| 16 layers, fixed sides and layers | 38,200 | 1 | 320,000 | 8 | 5,000 |

The two 300-net boards use the same code to join exits as the large carrier. Their exit options did not change.
The four runs of each test gave identical copper and layer assignment hashes.
The three original tests kept the counts and hashes from the [first screen](../2026-12-17_gpu2-synthetic/screen.txt).
The fixed sides and layers reduce the set of candidates. This check does not connect the four-sided result.

The screen exported the three connected boards from the 16-thread HIP runs.
All 12 [board and project files](files.sha256) matched the CPU exports byte for byte.
The large board kept the same 10,000 pads and two pads per net. It has 31,600 track segments and 8,200 vias.
The [KiCad checks](screen.txt) used the Python module and the separate check without it.
The module counted 300, 300 and 5,000 opens before routing and zero after routing.
The second check gave the same counts. It used the CLI reports and counted connections from geometry
when the list of open connections on the bare carrier stopped at 499.
KiCad 10.0.9 found zero new DRC errors with all track errors enabled.
See the reports for the [8-layer pairs](hip/synthetic-8-after.drc.json), [16-layer pairs](hip/synthetic-16-after.drc.json)
and [5,000-net carrier](hip/synthetic-16-carrier-after.drc.json).

The final CPU test compares the copper at both thread counts with the verified hash.
It checks that each straight link has two points on the same row or column.
All eight GPU2 tests passed with 20,485 assertions.

## Repeat the checks

Run the C++ tests with the filter `[gpu_bga_escape]`.
Use the [screen procedure](../2026-12-17_gpu2-synthetic/README.md#procedure) with at most two build jobs on this PC.
If Clang cannot find the device libraries on Windows, set `HIP_DEVICE_LIB_PATH` to the
`lib/llvm/amdgcn/bitcode` directory in TheRock before the build.
For this check, we ran `kr_gpu2_screen --scores` and `kr_gpu2_screen OUTPUT_DIRECTORY` in sequence.
We then called `check_board()` in `experiments/gpu_bga/check.py` on the saved files.
We used KiCad Python with `KR_NO_SWIG=0` and Python 3.15.3 with `KR_NO_SWIG=1`.
Use `off_board=False` to count all open connections. The bare carrier DRC list stops at 499.

Item 5 must supply the real boards. The full routing comparison needs exclusive Step M2 tests.
These checks give no speed result or decision on item 84.
