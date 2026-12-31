# Item 217. Vulkan placement on StudyPC, 30 December 2026

PC in use — functional, repeatability, discrete-adapter selection, and KiCad 10.0.9 DRC verification only (no speed claim)

The base was `2829a362f608ff4308aba81e9cd347aa33ee9af8`. StudyPC ran
Windows 11 Pro on a Ryzen 9 9950X3D2. Both the integrated adapter and
the discrete AMD Radeon RX 9070 XT were present. Every GPU run selected
the latter. Vulkan reported device type 2 (discrete), vendor ID 4098,
device ID 30032, driver version 8389030 and API version 4211054.

| Board | Placer | Start | Routed | Vias | Length (mm) | Expansions | KiCad errors | Unconnected |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| reuse-target | Default CPU | – | 3/3 | 0 | 31.5760 | 21,123 | 0 | 0 |
| reuse-target | Vulkan | 7 | 3/3 | 0 | 40.5012 | 1,878 | 0 | 0 |
| ecc83-pp | Default CPU | – | 20/20 | 1 | 276.0231 | 224,752 | 0 | 0 |
| ecc83-pp | Vulkan | 4 | 20/20 | 0 | 285.5700 | 100,801 | 0 | 0 |
| dense | Default CPU | – | 10/10 | 2 | 21.9735 | 17,964 | 0 | 0 |
| dense | Vulkan | 2 | 10/10 | 2 | 44.3617 | 93,112 | 0 | 0 |

Start numbers begin at zero. Expansions count only the retained route.
Item 46 ranks connections first, then fewer vias, then shorter length.
The GPU saved a via on ecc83-pp. The CPU produced shorter routes with
the same via count on both synthetic boards.

## What ran

The standalone entry point `place_board_vulkan` requires a discrete compute
queue, storage for the grid, a 32-byte push constant range, 2,048 shared
bytes, 64 lanes and enough groups for all starts. It resolves a case-sensitive
name substring to a unique full name. If several names qualify, it takes
the first in lexical order. It excludes duplicate full names because the
existing dispatch interface cannot distinguish them. It returns the CPU
grid result and a reason if selection or dispatch fails.

The pinned `src/gpu_placer.cpp` already implements the Vulkan pipeline.
Both translation units embed the same generated SPIR-V initializer.
One command buffer runs 120 steps, alternating input and output banks
with a compute barrier after each step and a host barrier before readback.
Each of eight groups computes a 16 by 16 density grid for both sides.
The CPU legalizes and checks each start before the place-route loop scores it.
All eight starts on every run passed. The harness independently rechecked
locked poses, hard fences, courtyard overlaps and pad containment at the
scorer boundary. All counts were zero. The retained routes passed the
internal verifier.

[results.json](results.json) contains the raw hashes. Four one-thread runs
and one four-thread run gave identical PCB and placement-report bytes per
board. Run 3 also selected by `--device-name "9070 XT"`. The extended device
report matched on every run. The ordinary CPU mode of the same executable
matched the separate pinned build byte for byte on all three boards.
KiCad checked each distinct CPU and GPU output with zone refill and project
rules. The original demo, automatic planes and an explicit plane were each
refused before output.

## Cross-device comparison

The [M5 Max record](../2026-12-29_item217-m5max-metal-placer/results.json)
has two PCB inputs. The input and both output PCBs matched for reuse-target.
KiCad on Windows saved ecc83-pp with CRLF. A second five-run sweep on a
copy with LF produced the exact M5 Max input, default CPU PCB and Metal PCB
hashes. The winning starts and scores also matched. The device fields of
the GPU reports differ. The raw Windows results and separate LF run are
both recorded. No M1 Max placement record was present at this base.

The pinned dense case is a C++ test fixture. For KiCad we used its six
two-pad parts, nets A and B, locked U0, back-side U5 and non-exclusive
U1 fence. The PCB uses the native CLI net weights. The C++ test retains
the original 2:1 weights. The floorplan uses the placer's Y-up coordinates.
Both hard checks passed. The exact PCB and floorplan are in `dense.input_text`
and `dense.floorplan` in the record.

## Repeat the standalone build

Use an x64 MSVC developer prompt at the repository root with Vulkan SDK
1.4.370.0 and a local Release Catch2 build. Set `B` to an empty build
directory outside the checkout and `C` to the directory containing
`catch2-src` and `catch2-build`. Use paths without spaces for these two
variables. Only the standalone loop object redirects the scorer call.
The shared sources, production CLI and build configuration are unchanged.

```bat
cmake -S . -B %B%/base -G Ninja -DKR_BUILD_TESTS=OFF -DKR_WERROR=ON -DCMAKE_BUILD_TYPE=Release
cmake --build %B%/base --target hyperroute
set F=/nologo /std:c++20 /EHsc /permissive- /bigobj /utf-8 /W4 /WX /MD /O2 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /DKR_EXACT_SIMD_X86_64=1 /Iinclude /Isrc /I%B% /I%B%/base/generated /external:I"%VULKAN_SDK%/Include" /external:W0
set L=%B%/base/kr_core.lib %B%/base/kr_worker_io.lib "%VULKAN_SDK%/Lib/vulkan-1.lib" ws2_32.lib shell32.lib advapi32.lib userenv.lib setupapi.lib cfgmgr32.lib wintrust.lib crypt32.lib winhttp.lib user32.lib gdi32.lib ole32.lib oleaut32.lib uuid.lib comdlg32.lib
glslc --target-env=vulkan1.0 experiments/native_gpu/placer_density.comp -o %B%/grid.spv || exit /b 1
spirv-val --target-env vulkan1.0 %B%/grid.spv || exit /b 1
glslc --target-env=vulkan1.0 -mfmt=c experiments/native_gpu/placer_density.comp -o %B%/placer_density.inc || exit /b 1
cl %F% /c /DKR_GPU_PLACER src/gpu_placer.cpp /Fo%B%/grid.obj || exit /b 1
cl %F% /c /DKR_GPU_PLACER src/placer_vulkan.cpp /Fo%B%/adapter.obj || exit /b 1
cl %F% /c /Dplace_board_gpu=place_board_discrete src/place_route_loop.cpp /Fo%B%/loop.obj || exit /b 1

cl %F% /DKR_ITEM217_CLI tests/test_item217_vulkan_placer.cpp /Fo%B%/sweep.obj %B%/loop.obj %B%/adapter.obj %B%/grid.obj %L% /Fe%B%/live.exe || exit /b 1
cl %F% /DKR_REQUIRE_RX9070XT /I%C%/catch2-src/src /I%C%/catch2-build/generated-includes tests/test_item217_vulkan_placer.cpp /Fo%B%/tests.obj %B%/adapter.obj %B%/grid.obj %C%/catch2-build/src/Catch2Main.lib %C%/catch2-build/src/Catch2.lib %L% /Fe%B%/test.exe /link /SUBSYSTEM:CONSOLE || exit /b 1
%B%/test.exe || exit /b 1
```

Check the SHA-256 of `grid.spv` against the record. We also decoded the
hexadecimal initializer as little-endian 32-bit words and compared every
byte with the validated module. The live test fails on fallback or a
different adapter. For a portable build, compile both placer sources and
the test without the Vulkan or standalone CLI definitions and link with
the core and Catch2. The normal project test target does not yet include
this file.

Use KiCad's bundled Python to run `tools/kicad_roundtrip.py prepare` on
the installed ecc83-pp demo. Keep the copied project beside each output.
Use `tests/fixtures/reuse-target.kicad_pcb` directly. Write the dense
input text as UTF-8 bytes and serialize the floorplan to a separate JSON
file. Supply `--floorplan` for dense. Run each board with the following
options, changing the thread count to 4 for the fifth run. For CPU checks
omit `--placer-gpu` and compare against the base executable.

```bat
%B%/live.exe --pcb-in %INPUT% --place all --place-rounds 1 --threads 1 --placer-gpu --place-report %REPORT% --pcb-out %OUTPUT%
kicad-cli pcb drc --refill-zones --severity-error --format json -o %DRC% %OUTPUT%
```

Check the eight `checked` rows for four zeroes each (overlaps, placement
violations, parts with pads outside, locked moves). The `item217` row
contains the extended JSON. Require eight scored starts, the discrete
device, the Vulkan variant and an empty fallback reason. Compare both
files by SHA-256. Require empty `violations` and `unconnected_items` arrays.

## Verification and integration

- MSVC 19.52 Release with /W4 /WX passed 539 assertions in four cases.
  LLVM coverage with clang-cl on the live adapter was 105/107 lines
  (98.13%) of `src/placer_vulkan.cpp`.
- WSL GCC 13.3 and 14.2 at -O3 -Wall -Wextra -Werror each passed 527
  assertions. Both `strace -f -qq -e trace=network` logs were empty.
  Clang 18.1.3 with ASan and UBSan passed all 527 assertions. LLVM
  covered 71/71 portable lines. These figures exclude the shader.
- For integration, add the source and tests to the normal targets, route
  Vulkan requests through the new entry point and retain its adapter
  fields in the placement report. Keep the CPU and Metal paths unchanged.
  Replace the standalone redirection with that direct call. Reserve
  `KR_REQUIRE_RX9070XT` for the StudyPC live test. The equal-time
  placement-corpus study remains open.
