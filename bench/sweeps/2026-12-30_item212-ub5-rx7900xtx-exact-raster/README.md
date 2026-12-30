# Item 212 · AMD exact raster and conservative coverage

**Measured on Linux `ub-5`, AMD Radeon RX 7900 XTX (`gfx1100`) — no StudyPC speed claim.**

Base `2829a362f608ff4308aba81e9cd347aa33ee9af8`, 30 December 2026. Ryzen 9 7940HS,
Linux 7.0.0-56-generic, HIP 7.1.52801, Clang 21.1.8, RADV NAVI31 Mesa 26.2.4.
This is an opt-in comparison of the four raster operations. The router, its build
defaults and the StudyPC gate are unchanged.

## Cell checks

All four HIP outputs matched on **1,314,066 cells each** per round. All cases
had five equal SHA-256 digests, equal to CPU and to a separate run reusing a
primed allocation filled with 0xa5 before every call. Each digest covers the
row-major occupancy and zone bytes, compact IDs, sizes, main ID, surviving
count and squared distances, in that order per layer (little-endian, 32-bit
labels and 64-bit distances). Every cell and island summary is also compared
directly. A fallback during a hardware comparison fails the test.

| Case | Grid × layers | Cells | Static | Zone | IDs | Squared EDT |
|---|---:|---:|---:|---:|---:|---:|
| Small | 48 × 32 × 1 | 1,536 | 0 | 0 | 0 | 0 |
| Medium | 192 × 128 × 4 | 98,304 | 0 | 0 | 0 | 0 |
| Large | 384 × 256 × 12 | 1,179,648 | 0 | 0 | 0 | 0 |
| USB-C | 153 × 113 × 2 | 34,578 | 0 | 0 | 0 | 0 |

The last four columns count mismatches. Synthetic layers vary four overlapping
rectangles, touch grid edges, use strict half-cell clearance and a half-open
zone, then label the surviving cells. EDT uses 64 separate sites per layer
to bound the cost of the exhaustive CPU oracle. The real fixture
`tests/fixtures/protection_switch/usb_c.kicad_pcb` supplies all 217 straight
segments, both zone outlines and their clearances. Decimal mm are converted
to integer nm with Y inverted and 250 µm pitch. EDT sites use nearest grid
centres to track starts. This tests geometry, without net exemptions, zone
refill or a full routing run.

The CPU uses `src/exact_raster.cpp` with Metal disabled, ORs the individual
obstacle masks and calls the production four-neighbour flood fill through
`cpu_islands`. HIP evaluates the same packed centre predicates, including
high and low halves of squared cross products. It joins components towards
their minimum index and ranks roots on the device. The host totals the returned
sizes and selects the first largest island. Two nearest-site row scans and an
integer lower envelope down columns preserve UINT64_MAX for empty seed sets.
Tests also cover slivers, chordal arcs, tangencies, degenerate and translated
shapes, holes, closed edges, many tied islands, random masks and distances
above 32 bits. The backend reports disabled, unavailable, over-budget,
unsupported geometry and device errors separately, then recomputes on CPU.

## End-to-end phase timing

One warm-up, then AB, BA, AB, BA, AB. A is CPU. B runs HIP followed by the
Vulkan variants on synthetic masks. Each phase covers all layers sequentially.
Steady-clock measurements include host packing, transfers, dispatch, execution,
synchronization, full host readback and output construction. Device setup,
pipeline creation, input generation, mask combination between phases, hashing
and comparisons are outside the timers. The exhaustive CPU reference scans
each entire grid per obstacle and each seed per cell for EDT. These costs
cannot be extrapolated to the router's clipped static build or a linear CPU EDT.

Median ms, CPU / HIP. Every CPU versus HIP range was disjoint. Bold indicates
the lower range. [results.json](results.json) includes every sample, minimum,
median, maximum, range, spread (max minus min), verdict, hash and memory reading.

| Case | Static build | Zone | Island labels | Squared EDT |
|---|---:|---:|---:|---:|
| Small | 3.769 / **0.312** | **0.117** / 0.134 | **0.013** / 0.300 | **0.199** / 0.255 |
| Medium | 246.037 / **1.364** | 7.963 / **0.583** | **0.682** / 1.908 | 12.935 / **2.788** |
| Large | 2830.899 / **3.956** | 91.610 / **3.036** | **8.035** / 12.335 | 137.875 / **23.317** |
| USB-C | 419.614 / **1.302** | 2.586 / **0.331** | **0.455** / 0.877 | 6.412 / **1.089** |

Process high-water RSS reached 318,548 KiB. The highest sampled device VRAM
counter was 12,468,785,152 bytes. This device-wide counter includes other
clients and is sampled between runs, so transient peaks can be missed.
Retained HIP scratch peaked at 2,457,600 bytes per backend (timed and poison
instances). The Vulkan SSBO and cached readback buffer each used 393,216 bytes.
The host was shared and clocks were uncontrolled.

## Vulkan conservative rasterization

The live `VK_EXT_conservative_rasterization` probe returned 0 for both
`primitiveOverestimationSize` and `maxExtraPrimitiveOverestimationSize`,
false for `conservativePointAndLineRasterization`, true for
`degenerateTrianglesRasterized` and true for `primitiveUnderestimation`.

A headless Vulkan 1.3 pipeline draws triangle strips in
`VK_CONSERVATIVE_RASTERIZATION_MODE_OVERESTIMATE_EXT` with zero extra size.
Fragments atomically OR an integer SSBO. Vertices map the first centre to
(0.5, 0.5). Obstacles use their half-cell-expanded bounding rectangles, which
have the same centre hits as strict clearance here. Zone edges pass through
centres. The raw test includes touched pixels even when their centres fail the
CPU predicate. Each row counts unique cells after overlapping draws.

| Case | Mask | Raw agree | Extra | Missed | Median ms raw / filtered / inset |
|---|---|---:|---:|---:|---:|
| Small | Static | 1,404 | 132 | 0 | 0.192 / 0.092 / 0.084 |
| Small | Zone | 1,461 | 75 | 0 | 0.085 / 0.082 / 0.083 |
| Medium | Static | 96,169 | 2,135 | 0 | 0.933 / 0.785 / 0.769 |
| Medium | Zone | 97,053 | 1,251 | 0 | 0.768 / 0.765 / 0.772 |
| Large | Static | 1,166,781 | 12,867 | 0 | 7.557 / 7.629 / 7.831 |
| Large | Zone | 1,172,061 | 7,587 | 0 | 7.919 / 7.920 / 7.880 |

**Raw Vulkan fails Class A** with 24,047 extra cells and zero misses.
Two separate draws per workload tested refinements. An integer fragment
predicate accepts only cells inside the exact half-open bounds. The inset
variant snaps vertices a quarter pixel inside those bounds. Both agreed on
all 2,558,976 comparisons each. These are rectangle-specific results. Keep
conservative coverage as a Class B candidate filter and use integer predicates
for the final stamp. No general snapping rule for capsules or arbitrary
polygons follows from this experiment.

## Offline reproduction

Run in Bash at the checkout root with a local Catch2 3.7.1 build. Set
`CATCH_SRC` and `CATCH_BUILD` to its source and build directories. The live
test also needs HIP, Vulkan-Hpp, glslang, SPIR-V Tools, nlohmann-json,
OpenSSL and the RX 7900 XTX. Set `KR_VRAM_USED` to that card's sysfs
`mem_info_vram_used` file, and select the card with `ROCR_VISIBLE_DEVICES`
(index 0 here). The test selects the Vulkan device by vendor and model.

```bash
set -eu
mkdir -p out
flags=(-std=c++20 -O3 -Wall -Wextra -Werror -ffp-contract=off -Iinclude -Isrc
       -ffunction-sections -fdata-sections)
src=(src/{exact_geometry,geometry,power_planes,sexpr,exact_raster,exact_raster_amd}.cpp
     tests/test_item212_amd_exact_raster.cpp)
catch=(-isystem "$CATCH_SRC/src" -isystem "$CATCH_BUILD/generated-includes"
       -Wl,--gc-sections -L"$CATCH_BUILD/src" -lCatch2Main -lCatch2)
for cxx in g++-13 g++-14; do
    "$cxx" "${flags[@]}" "${src[@]}" "${catch[@]}" -o "out/$cxx"
    "out/$cxx"
done
clang++ "${flags[@]}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    -fno-omit-frame-pointer "${src[@]}" "${catch[@]}" -o out/san
out/san
for stage in vert frag; do
    sed -n "/^\\/\\/ BEGIN $stage$/,/^\\/\\/ END $stage$/p" tests/test_item212_amd_exact_raster.cpp >"out/raster.$stage"
    glslangValidator -V --target-env vulkan1.3 "out/raster.$stage" -o "out/raster.$stage.spv"
    spirv-val --target-env vulkan1.3 "out/raster.$stage.spv"
done
hipcc --offload-arch=gfx1100 "${flags[@]}" -DKR_ENABLE_HIP_RASTER \
    -c experiments/native_gpu/raster_hip.hip -o out/hip.o
hip=(-DKR_ENABLE_HIP_RASTER out/hip.o -lamdhip64)
clang++ "${flags[@]}" -DKR_RASTER_SWEEP "${src[@]}" "${catch[@]}" "${hip[@]}" \
    -lvulkan -lcrypto -o out/sweep
ROCR_VISIBLE_DEVICES=-1 out/sweep '[.no-device]'
VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=1 \
    strace -f -qq -e trace=network -o out/network.log out/sweep
test ! -s out/network.log
out/sweep --order decl
for kind in portable live; do
    extra=()
    if [[ $kind == live ]]; then extra=("${hip[@]}"); fi
    clang++ "${flags[@]}" -fprofile-instr-generate -fcoverage-mapping "${src[@]}" \
        "${catch[@]}" "${extra[@]}" -o "out/$kind-cov"
    LLVM_PROFILE_FILE="out/$kind.profraw" "out/$kind-cov"
    llvm-profdata merge -sparse "out/$kind.profraw" -o "out/$kind.profdata"
    llvm-cov report "out/$kind-cov" -instr-profile="out/$kind.profdata" src/exact_raster_amd.cpp
done
```

The sweep writes `out/results.json`. Record timings from the untraced run.
GCC 13.4 and 14.3 and Clang ASan/UBSan passed 536 assertions each. The live
suite passed 4,705 assertions and the hidden-device case passed two more.
Portable and HIP-enabled LLVM line coverage of `src/exact_raster_amd.cpp`
was 114/114 and 106/106 respectively. Shader compilation, SPIR-V validation
and Vulkan synchronization validation passed. The traced runs had zero
network syscalls.
