# Gridless track and via replay

This standalone prototype compares a single CPU thread, Vulkan compute traversal of the same median-split bounding-volume hierarchy, and Vulkan hardware ray queries against procedural boxes. Every backend returns candidate obstacle IDs. The same CPU segment-distance and layer-overlap test refines those candidates. An exhaustive scan of every obstacle checks the result after timing.

## Screen on Lee's PC

On the dense `fb_t2q_human` window, 4,096 probes against 947 obstacles took 4.801 ms on the CPU, 4.035 ms with GPU compute, and 2.349 ms with hardware ray queries, including CPU refinement. With 32 probes, the same methods took 0.069, 1.994 and 0.278 ms. The CPU had the lowest cold time in all six inputs. The 4,096-probe RT cold median on this window was 210.610 ms.

[Median and range by input](RESULTS.md) · [Individual runs and input hashes](measurements.json)

Measured on 27 November 2026 on the Windows PC in use. CPU reported AMD Ryzen 9 9950X3D2, 16 cores and 32 logical processors. Both GPU paths selected the AMD Radeon RX 9070 XT, driver 26.11.2. Release build with Visual Studio 18, MSVC tools 14.52.37025, Vulkan SDK 1.4.363.1 and KiCad 10.0.8. Router source base `e53a43c`. The timed replay was built separately from HyperRoute. Each input used all six backend orders once, shuffled with a fixed seed, one process at a time. The 4,096-probe sets use sparse and dense 10 × 10 mm windows from `fb_t2q_human` and `orangecrab_ext_pll`. Two smaller sets use the same dense `fb_t2q_human` window.

**How to read the timings.** Each invocation performs one dispatch. The query timer starts after upload, pipeline creation and index construction, and includes command recording, dispatch, wait and readback. Cold time covers those setup costs, teardown and CPU refinement. It excludes file input, shared scene preparation, process launch and the exhaustive validation pass. Query timings assume the probes are already available. The prototype does not measure time spent waiting for a real router to generate a batch. CPU times use one thread. Each GPU uses its own traversal implementation. The timing cannot separate the hardware from differences in tree construction or driver code.

**Workload limits.** The extractor uses existing straight tracks and vias as held-out probe sources and generates translated copies. It models 150 µm clearance, physical layer spans and capsule geometry in integer micrometres. Exact tangency counts as a blocker. It omits pads, arcs, board edges, zones, holes, per-net exemptions and class rules. The probe order and batch sizes are experimental. Whole-board routing time, connectivity and KiCad DRC need a live integration. The binary returns a dense bit per probe and obstacle, so replay memory grows with both counts.

## Build and run

Use a C++20 compiler, CMake, Vulkan headers and loader, and `glslc`. RT also requires Vulkan acceleration structures, buffer device addresses and ray queries. The RT mode exits with an error if the selected hardware cannot run it. From a Windows terminal at the repository root:

```powershell
$env:VULKAN_SDK = 'C:\VulkanSDK\1.4.363.1'
$b = 'D:\hr-gridless-build'
cmake -S bench/gridless_rt -B $b -G 'Visual Studio 18 2026' -A x64
cmake --build $b --config Release
ctest --test-dir $b -C Release --output-on-failure
$kpy = 'C:\Program Files\KiCad\10.0\bin\python.exe'
& $kpy -m unittest discover -s tests/python -p test_gridless_replay_extract.py
& $kpy bench/gridless_rt/extract_replay.py bench/corpus/krt/fb_t2q_human.kicad_pcb --sparse "$b/fb-sparse.txt" --dense "$b/fb-dense.txt"
& $kpy bench/gridless_rt/extract_replay.py bench/corpus/krt/orangecrab_ext_pll.kicad_pcb --sparse "$b/orange-sparse.txt" --dense "$b/orange-dense.txt"
python bench/gridless_rt/compare.py --exe "$b/Release/gridless_rt.exe" --shaders $b --out "$b/screen.json" "$b/fb-sparse.txt" "$b/fb-dense.txt" "$b/orange-sparse.txt" "$b/orange-dense.txt"
```

Use `--queries 32` or `--queries 256` with the extractor for the smaller batches. To run a single backend, use `gridless_rt MODE FILE SHADER_DIRECTORY`, where MODE is `cpu`, `compute` or `rt`.

## Checks

The boundary fixture has 33 obstacles and 13 probes, including containment, endpoint contact, tangency, a diagonal bounding-box false positive and an inner-layer via hit. Hand-specified expected IDs test the exhaustive reference independently. The edit test replaces one obstacle, reuses the old index candidates, and puts the replacement on a CPU list for refinement. It checks both a removed and an added blocker against a fresh exhaustive scan. Live GPU index updates still need timing.

All seven CTest cases and five extractor tests passed. All 108 timed runs returned zero missing blockers and zero refined differences. Production router integration, full KiCad DRC and a 29-board timing comparison remain outside this standalone screen.
