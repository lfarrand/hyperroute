# Item 84. Synthetic GPU2 screen on the RX 9070 XT

This screen checks two advisory operations. The GPU calculates fixed-point scores for escape candidates and layer assignments.
The CPU checks each score against the reference result.
If the scores are different, the CPU keeps the reference batch and the screen reports an error.
The CPU applies the live bus and tile costs, resolves ties, and checks the geometry.
The layer assignment check runs independently of the escape check.

## Results on December 17, 2026

The [screen output](screen.txt) comes from `b1bde0b88b8ec26a0c0752ab06b6b3eb1219e962` on top of `main` at `8f44be78`.
CPU and HIP gave identical copper and layer assignment hashes with 1 and 16 CPU threads on each synthetic board.
The CPU found no incorrect scores, open escape paths or clearance errors.
The table gives the GPU work for one run per board. The layer counts include all refinement passes.

| Synthetic board | Nets with assignments | Escapes | Escape rows / launches | Layer rows / launches | KiCad opens before / after | New DRC errors |
|---|---:|---:|---:|---:|---:|---:|
| 8 layers, pairs | 300 | 600/600 | 24,360 / 1 | 7,200 / 3 | 300 / 0 | [0](synthetic-8-after.drc.json) |
| 16 layers, pairs | 300 | 600/600 | 21,960 / 1 | 19,200 / 4 | 300 / 0 | [0](synthetic-16-after.drc.json) |
| 16 layers, escape only | 5,000 | 10,000/10,000 | 1,452,000 / 23 | 320,000 / 8 | No full route | No full route |

The separate score test checks half units, costs above 32 bits and illegal layers.
Each kernel processes 65,537 rows in two launches. The final launch has one row.
Five consecutive tests and the CTest run gave zero incorrect scores.

## Test conditions

The PC was **in use**. The checks used ordinary pages.
The PC has a Ryzen 9 9950X3D2 (16 cores, 32 threads) and a Radeon RX 9070 XT (gfx1201).
The Windows driver version was 32.0.32031.5009.

MSVC 19.52.37032 built the host code. AMD Clang 24.0.0git built the HIP code with TheRock 10.2.0 and HIP 7.16.
KiCad 10.0.9 did the DRC checks.

Each launch uses at most 65,536 rows. Each thread calculates one score.

An initial HIP event check gave a [negative interval](event-error.txt) (`-0.279700 ms`) for 65,536 rows.
The host now uses a monotonic clock from launch through `hipDeviceSynchronize()`.
The screen stops if this interval exceeds 2 s. This WDDM check includes host delays.

The screen gives no speed result.
A full comparison needs an exclusive Step M2 test on the PC.
Item 5 must supply the real carriers.

## Synthetic boards

The 8-layer and 16-layer boards each have five pairs of 12 × 10 arrays.
The pitches are 1.0 mm and 0.8 mm, respectively.
Only the two adjacent halves of each pair carry nets. The other pads remain obstacles.
The fixture connects opposite exits with straight tracks on the same layer.
The CPU checks each connection with `copper_connected()` and checks the copper with `verify_routes()`.

The project files specify 0.10 mm tracks and clearance.
The 0.30 mm vias have 0.15 mm drills and 0.075 mm annular rings.
The minimum hole clearance and hole separation are 0.25 mm. The minimum edge clearance is 0.50 mm.
The check uses the repository DRC harness at error severity before and after the addition of copper.

The large 16-layer carrier has 100 arrays of 10 × 10 balls at 0.8 mm pitch.
All four exit sides are available. The CPU checks the path from each pad to its exit on the selected layer.
These paths stop at the exits. The 5,000 nets need further routing between arrays.
The KiCad check applies only to the two boards with complete connections.

## Procedure

Use an x64 Visual Studio developer shell. Set `HIP_PATH` to the root of TheRock.
Include the HIP and KiCad 10.0.9 binary directories in `PATH`.
Set `$build` to an external build directory. Use the shared router lock for the functional check on this PC.

```powershell
cmake -S . -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_GPU2_SCREEN=ON
cmake --build $build --target kr_gpu2_screen --parallel 3
ctest --test-dir $build -R '^gpu2_(scores|synthetic)$' -V
```

The check writes the boards, projects and DRC reports to `gpu2-boards` in the build directory.
The option defaults to `OFF`. The production router does not call either kernel.
