# Item 150. Check the steady thermal model

19 December 2026. Original reference cases at `45cd6f567db40713e75d40b4d59ea4ed312948ec`.
Native Windows x64, MSVC 19.52.37032.0, Release. All temperatures are **simulated**.
There is no measurement of a physical board here. Do not use these results to approve a part rating.

## Plate

Use the [published cases](../../../docs/research/tool-trawl-2026-12-16/FYTA.md) from
FYTA `dc904df9`. The plate is 60 mm square. Each face has 35 µm of copper.
Use 400 W/(m·K) for copper. The 1.5 mm laminate has in-plane conductivity 0.81
and normal conductivity 0.29 W/(m·K). The film coefficient on each face is
10 W/(m²·K). Insulate the edges. Apply 1 W uniformly to the central 5 mm square
on top. Weight each cell by its area inside the square. Ambient is 25 °C.

All values below are rises in K. Differences are HyperRoute minus the reference.
The published peaks are 34.14 K and 18.20 K.

| Cell (mm) | Top mean | Bottom mean | Top peak | Difference | Bottom peak | Difference |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 14.239035 | 13.538743 | 33.18784 | −2.789% | 17.96270 | −1.304% |
| 0.5 | 14.239035 | 13.538743 | 33.55326 | −1.719% | 17.98356 | −1.189% |
| 0.25 | 14.239035 | 13.538743 | 33.56756 | −1.677% | 17.98272 | −1.194% |

Let H = hA = 0.036 W/K. Let G = A / (0.0015/0.29 + 0.000035/400).
The second term includes half of each foil. For top and bottom means T and B,
H(T + B) = 1 W and G(T − B) = HB. The test checks both means within 0.000001 K
on each grid. With normal conductivity set to 0.029, the bottom peak misses
the reference by 6.224 K. The 5% check detects this error even when energy balances.

## Disc

Use radius R = 20 mm, thickness d = 1.6 mm and isotropic conductivity k = 1 W/(m·K).
Apply 1 W uniformly to the central circle of radius a = 1 mm on top. Insulate the
rim and the rest of the top. Use h = 10 W/(m²·K) below. Ambient is 25 °C.

For each positive root u of J₁(u) = 0, set λ = u/R and t = tanh(λd).
The insulated rim gives the roots. Integrating J₀ over the source gives one
factor of 2J₁(λa)/(λa) for the load and another for the mean. The film below
gives the surface impedance. In metres, the mean rise for 1 W is

```text
[d/k + 1/h + Σ (2 J₁(λa)/(λa J₀(u)))² (1 + ht/(kλ))/(h + kλt)] / (πR²).
```

The constant mode is the first two terms. The sum with 4,096 roots gives
427.17760 K. This rounds to the published 427.2 K. Doubling the count from
2,048 changes the result by 0.00074 K. Both checks precede the comparison.

Use a 256-sided outline and the solver's cell-centre mask. Give each surface
node a nominal thickness of 1 nm because the solver requires positive thickness.
There is no copper. Use 32 × 32 samples per source cell for both input and mean.

| Cell (mm) | Source mean (K) | Difference (K) | Difference |
|---:|---:|---:|---:|
| 0.25 | 364.91111 | −62.26649 | −14.576% |
| 0.125 | 364.78747 | −62.39013 | −14.605% |
| 0.10 | 364.80403 | −62.37357 | −14.601% |

The two sheets put half the lateral conductance at each face. This spreads
heat immediately at the source. The analytic disc spreads it through the depth.
A finer surface grid leaves this approximation in place. The 15% regression
limit protects the current result. The error exceeds the 5% criterion to stop
item 151. Only the plate and disc apply to that decision.

## Independent uniform trace

Use [FieldCraft 0.9.1](https://github.com/tangency-labs/fieldcraft/releases/tag/v0.9.1)
at `e7b62333049ea788043becac7cf16c454f9b75e0`. The Windows x64 zip has SHA-256
`00b3586848be024a318bfd1b560a3f697274a3eb29eb0fdd9dd46b517353da12`.
The [generator](fieldcraft.py) uses only the Python standard library.
The [CI cases](../../../tests/test_thermal_verification.cpp) use the recorded
finest reference. They do not require FieldCraft.

Use a 20 × 1 mm strip with 0.2 mm of laminate. Add 35 µm of copper from
x = 5 to 15 mm across the full width. Fill the rest of that level with laminate.
Use the plate conductivities, film coefficients, ambient and insulated edges.
Use a fixed resistivity of 1.724 × 10⁻⁸ Ω·m and a synthetic current of 2 A.
Apply I²ρL/(wt) = 0.019702857143 W once. FieldCraft uses uniform volume heating.
HyperRoute uses equal power per trace cell. Neither run updates resistivity.

Compare the rise at mid-width and at the copper mid-plane. Use absolute
differences only if the reference magnitude is at most 0.000001 K. Otherwise
divide the signed difference by the reference. All ten rises exceed this limit.
FieldCraft uses linear hexahedra. One element spans the width because the data
are uniform across it. Average the two side nodes. HyperRoute interpolates
the four adjacent cell centres. It uses one temperature through the thickness. HR means HyperRoute and FC means FieldCraft.

| HyperRoute grid | FieldCraft grid | HyperRoute loss (W) | FieldCraft loss (W) |
|---|---|---:|---:|
| 80 × 4 | 80 × 1 × 6 | 0.019702857143 | 0.019702857151 |
| 160 × 8 | 160 × 1 × 12 | 0.019702857143 | 0.019702857158 |
| 320 × 16 | 320 × 1 × 24 | 0.019702857142 | 0.019702857138 |

FieldCraft loss is the integral of h times the rise over both faces.
HyperRoute reports the sum of the cell losses. For the plate, disc and trace,
the relative heat imbalance in HyperRoute was below 10⁻¹⁰.

The paired x coordinates give the same rises to the digits shown. Each group
of three columns goes from the coarsest grid to the finest. The last two
columns compare the finest grids.

| x (mm) | HR 1 (K) | HR 2 | HR 3 | FC 1 (K) | FC 2 | FC 3 | Δ (K) | Δ (%) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 5.5 / 14.5 | 62.59833 | 62.58338 | 62.57964 | 63.38819 | 63.46479 | 63.49679 | -0.91715 | -1.4444 |
| 6.5 / 13.5 | 62.79911 | 62.78425 | 62.78053 | 63.58423 | 63.66001 | 63.69169 | -0.91116 | -1.4306 |
| 7.5 / 12.5 | 62.94945 | 62.93465 | 62.93095 | 63.73219 | 63.80764 | 63.83919 | -0.90824 | -1.4227 |
| 8.5 / 11.5 | 63.04956 | 63.03480 | 63.03111 | 63.83072 | 63.90596 | 63.93742 | -0.90631 | -1.4175 |
| 9.5 / 10.5 | 63.09958 | 63.08484 | 63.08116 | 63.87995 | 63.95508 | 63.98650 | -0.90535 | -1.4149 |

The largest absolute difference is **0.91715 K** at 5.5 and 14.5 mm.
The largest relative difference is **1.4444%** there. No probe exceeds 5%.
The last refinement changes HyperRoute by at most 0.00374 K and FieldCraft by
0.03200 K. The remaining difference includes the use of a single sheet in
HyperRoute. FieldCraft resolves the temperature gradient through the laminate.

## Saved demo and replay

The [demo program](saved.cpp) reads the installed KiCad 10.0.9 board
`ecc83/ecc83-pp.kicad_pcb` without changing the routes. Its SHA-256 is
`dec4d97c6c0e4551e0d42dfa99e27d3cb64979f9d70a3ee0d44c2101881dfceb`.
The reader found 59 tracks, 33 pads, one pour and no vias. Use the solver's
rectangular domain, two 35 µm layers and 1,510 µm of dielectric. Apply a **synthetic**
0.1 A from P4 pin 1 to U1 pin 9. The [coupled result](saved.json) uses the
multigrid option without the bottleneck calculation. The 250 µm request
gave 200 × 179 × 2 = 71,600 cells. The two iterations gave 73.8734 µW of heat,
a peak rise of 0.01016 K and a relative heat imbalance of 3.38 × 10⁻¹¹.

Item 188 (`f2ce6a21`) changed the minimum copper fill for thin tracks.
The center line must cross the cell for the minimum to apply.
The previous check extended the cell by half the track width.
A separate build with only the previous check restored the original 73.1562 µW and 0.01000 K rise.
The current replay uses the item 188 check.

## Native Windows resource record (21 December 2026)

**PC in use — functional resource record, no speed claim.** Lee's PC ran Windows 11 Pro
on an AMD Ryzen 9 9950X3D2 (16 cores, 32 threads). The build used commit
`c6596e1bcb76281ca27824fd0cd5ed794c8e121d`, MSVC 19.52.37032.0, x64 Release and ordinary pages.
The PC used the High performance power plan.
The process read the installed KiCad 10.0.9 board with the SHA-256 above.
It used the original routes and the **synthetic 0.1 A** load.

| Quantity | Value |
|---|---:|
| Grid | 200 × 179 × 2 = 71,600 cells |
| Windows process peak working set (`PeakWorkingSetSize`) | 41,865,216 B (40,884 KiB) |
| Elapsed wall time, one invocation | 12.963070 s |
| Cell arrays in the result | 1,790,000 B |
| Relative heat imbalance | `3.37992369e-11` (limit `1e-10`) |

The thermal array uses 8 B per cell (572,800 B). The DC arrays use 17 B per cell (1,217,200 B).
Each cell has one byte for the active flag and two 8 B values for voltage and Joule heat.
The array total excludes allocation overhead, solver workspace and the executable.
The Windows peak includes all resident pages of the process.

A second run with the replay script used 41,213,952 B at peak and took 11.994773 s.
Both runs gave identical JSON while the PC was in use.

**Decision 39.** All temperatures are simulations. The ambient temperature is 25 °C.
The film coefficient is 10 W/(m²·K) on each face.
No hardware measurement validates these results. Do not use these results to certify a part for its rated limit.
Item 155 covers hardware validation.

### Replay on Windows

Run these commands from the repository root in an x64 Visual Studio developer command prompt.
Use a new external build directory. Set `FC` to the location of FieldCraft 0.9.1.

```bat
set "B=D:\hr-build-150"
set "V=%CD%\bench\sweeps\2026-12-19_item150-thermal"
set "FC=D:\fieldcraft-0.9.1-windows-x64\fieldcraft-cli.exe"
set "PCB=%ProgramFiles%\KiCad\10.0\share\kicad\demos\ecc83\ecc83-pp.kicad_pcb"
cmake -S . -B "%B%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON
cmake --build "%B%" --target kr_tests -j 3
"%B%\tests\kr_tests.exe" "[item150],[thermal_dc],[golden]"
cl /nologo /std:c++20 /EHsc /O2 /MD /WX /fp:strict /I include "%V%\saved.cpp" "%B%\kr_core.lib" /Fo"%B%\saved.obj" /Fe:"%B%\saved.exe"
cd /d "%B%"
python "%V%\fieldcraft.py" "%FC%"
saved.exe "%PCB%" > replay.json
fc.exe /b replay.json "%V%\saved.json"
```

For the resource check, save this code as `measure.py` in the build directory.
In the same command prompt, use `python measure.py` in place of the last two commands.
The clock starts before process creation and stops when the process exits.
Read the Windows counter before Python closes the process handle.

```python
import ctypes as c
import os
from pathlib import Path
import subprocess
import time

class Counters(c.Structure):
    _fields_ = [("cb", c.c_uint32), ("PageFaultCount", c.c_uint32),
                ("PeakWorkingSetSize", c.c_size_t), ("rest", c.c_size_t * 7)]

info = Counters(c.sizeof(Counters))
read = c.WinDLL("psapi", use_last_error=True).GetProcessMemoryInfo
read.argtypes = [c.c_void_p, c.POINTER(Counters), c.c_uint32]
with open("replay.json", "wb") as out:
    start = time.perf_counter()
    with subprocess.Popen([Path.cwd() / "saved.exe", os.environ["PCB"]], stdout=out) as proc:
        code = proc.wait()
        elapsed = time.perf_counter() - start
        if code:
            raise SystemExit(code)
        if not read(int(proc._handle), c.byref(info), info.cb):
            raise c.WinError(c.get_last_error())
print(info.PeakWorkingSetSize, "B", elapsed, "s")
if Path("replay.json").read_bytes() != (Path(os.environ["V"]) / "saved.json").read_bytes():
    raise SystemExit("The JSON files differ.")
```

### Replay on Linux

Use the same board file. Set `PCB` to its absolute path.
Run these Bash commands from the repository root on the native Ubuntu file system.
Use the Ubuntu Catch2 3.4.0 package. The three object files contain all cases with the specified tags.

```bash
B=../item150-clang
V=bench/sweeps/2026-12-19_item150-thermal
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON \
  -DCMAKE_CXX_COMPILER=clang++-18 -DCMAKE_CXX_FLAGS="-Werror -Wshadow"
objects=(tests/CMakeFiles/kr_tests.dir/test_{thermal_verification,thermal_dc,golden}.cpp.o)
ninja -C "$B" -j 3 kr_core "${objects[@]}"
(cd "$B" && clang++-18 -O3 -Werror -Wshadow "${objects[@]}" libkr_core.a \
  -lCatch2Main -lCatch2 -pthread -o kr_tests)
"$B/kr_tests" "[item150],[thermal_dc],[golden]"
clang++-18 -std=c++20 -O3 -Werror -Wshadow -Wall -Wextra -Wpedantic -ffp-contract=off \
  -Iinclude "$V/saved.cpp" "$B/libkr_core.a" -pthread -o "$B/saved"
"$B/saved" "$PCB" > "$B/replay.json"
cmp "$B/replay.json" "$V/saved.json"
sha256sum "$B/replay.json"
```

For GCC 13.3.0, build only the thermal solver and its dependencies in a separate directory.
Use the same board and the same `V` variable.

```bash
B=../item150-gcc
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON \
  -DCMAKE_CXX_COMPILER=g++ -DCMAKE_CXX_FLAGS="-Werror -Wsequence-point"
core=(board board_input current_infer current_sizing dc_cases dsn_reader geometry kicad_pcb
      operating_power part_data placement_io sexpr thermal_dc via_spans vmin_signoff workflow_parity)
objects=()
for unit in "${core[@]}"; do objects+=("CMakeFiles/kr_core.dir/src/$unit.cpp.o"); done
tests=(tests/CMakeFiles/kr_tests.dir/test_{thermal_verification,thermal_dc}.cpp.o)
ninja -C "$B" -j 3 "${objects[@]}" "${tests[@]}"
(cd "$B" && ar rcs libthermal.a "${objects[@]}" && g++ -O3 -Werror -Wsequence-point \
  "${tests[@]}" libthermal.a -lCatch2Main -lCatch2 -pthread -o thermal_tests)
"$B/thermal_tests" "[item150],[thermal_dc]"
g++ -std=c++20 -O3 -Werror -Wsequence-point -Wall -Wextra -Wpedantic -ffp-contract=off \
  -Iinclude "$V/saved.cpp" "$B/libthermal.a" -pthread -o "$B/saved"
"$B/saved" "$PCB" > "$B/replay.json"
cmp "$B/replay.json" "$V/saved.json"
```

MSVC on Windows and Clang 18.1.3 and GCC 13.3.0 on WSL Ubuntu produced identical bytes.
The current report adds `grid_pitch_disclosure` and `nonstandard_assumptions`.

The SHA-256 of [saved.json](saved.json) is
`4e0f3df22536a633e2d1775bb4ec0deac82ab3840860c654a82d369e605096bb`.

### Earlier Linux record (20 December 2026)

This record predates item 188. Use the [original JSON](https://github.com/lfarrand/hyperroute/blob/775ecb1ff881379e7707ebe66c5c9bf62b96b8f9/bench/sweeps/2026-12-19_item150-thermal/saved.json) for this run.
Built `kr_tests` and `saved.cpp` in native
WSL Ubuntu `ext4` with `clang++-18` 18.1.3 (Release, `-DKR_WERROR=ON`, `-ffp-contract=off`).
All `[item150]` (120 assertions), `[thermal_dc]` (463 assertions) and `[golden]`
(32 assertions) Catch2 tests passed with zero warnings and reproduced the plate,
disc and FieldCraft probe numbers above. Running `saved` on the same KiCad 10.0.9
`ecc83-pp.kicad_pcb` matched `saved.json` byte for byte (71,600 cells,
relative energy error `3.43261903e-11 <= 1e-10`). The returned result arrays
used `1,790,000 B` (`572,800 B` for `thermal_result.cell_temp_c` and
`1,217,200 B` for `dc_results[0]` active, voltage and Joule arrays; `25 B/cell`).
Linux process peak RSS (`/usr/bin/time -v`) was `40,812 KiB` and `40,532 KiB`
across two runs (`VmHWM` `40,856 KiB`, post-solve `VmRSS` `23,248 KiB`).
Elapsed wall time was `3.44 s` and `3.18 s` (WSL Ubuntu, PC in use — no speed claim).
