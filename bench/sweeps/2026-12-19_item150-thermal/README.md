# Item 150. Check the steady thermal model

19 December 2026. HyperRoute solver at `45cd6f567db40713e75d40b4d59ea4ed312948ec`.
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
gave 200 × 179 × 2 = 71,600 cells. The two iterations gave 73.1562 µW of heat,
a peak rise of 0.01000 K and relative energy error 3.43 × 10⁻¹¹.

Run these commands from the repository root in an x64 Visual Studio developer
command prompt. Use a new external build directory. FieldCraft writes the
three input scripts and probe CSV files in that directory.

```bat
set "B=D:\hr-build-150"
set "V=%CD%\bench\sweeps\2026-12-19_item150-thermal"
set "FC=D:\fieldcraft-0.9.1-windows-x64\fieldcraft-cli.exe"
cmake -S . -B "%B%" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "%B%" --target kr_tests -j 2
"%B%\tests\kr_tests.exe" "[item150]" -s
cl /nologo /std:c++20 /EHsc /O2 /MD /fp:strict /I include "%V%\saved.cpp" "%B%\kr_core.lib" /Fo"%B%\saved.obj" /Fe:"%B%\saved.exe"
cd /d "%B%"
python "%V%\fieldcraft.py" "%FC%"
saved.exe "%ProgramFiles%\KiCad\10.0\share\kicad\demos\ecc83\ecc83-pp.kicad_pcb" > replay.json
```

**Linux verification (20 December 2026).** Built `kr_tests` and `saved.cpp` in native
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

**Still open.** Record elapsed time and Windows process peak memory for this same
saved-board command on Lee's PC against the cell count. Use an exclusive
[PC slot](../../../docs/BENCHMARKS.md#pc-timing-protocol), ordinary pages,
a discarded warm-up and the power and sleep checks. Record the executable
revision, compiler, board hash, load and repeat results. Check that the grid,
heat and convergence match. No exclusive-PC timing run has occurred yet.
