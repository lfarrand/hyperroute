# M4 Pro checks for items 137, 321, 323 and 96

30 December 2026. Tested `ea3fdcd7a5bbe9025348bd0de59318fc67143e77` from
`origin/merge-train-29` on a 12-core Apple M4 Pro running macOS 27.3.1 arm64.
Apple Clang 21.0.0, CMake 4.5.2, Ninja, Release, local Catch2 3.7.1.
Both KiCad's bundled Python and the CLI reported 10.0.9. All exports, imports
and pictures used that Python. Builds and checks ran offline.

[results.json](results.json) records the measurements. Run
`python3 tests/python/test_m4pro_items_321_323_96_macos14.py` to check the record.

## 137. The stock build still needs a compatibility fix

With just `-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0`, Apple libc++ rejected floating-point
`std::from_chars` in `strict_json.hpp`, `eagle_reader.cpp` and `cross_format.cpp`.
It requires macOS 26.0. **The passing build below used a temporary header
outside the checkout.** It establishes what can be built with a backport.
The binaries ran on macOS 27.3.1. A test on macOS 14 remains open.

For the experiment, use the following file as
`$BACKPORT/__charconv/from_chars_floating_point.h` with fast_float v8.0.2
(`50a80a73ab2ab256ba1c3bf86923ddd8b4202bc7`). This replaces one private
libc++ header for the build. It supports the decimal modes in use here and
rejects hexadecimal floats. Before shipping, provide a supported parser
fallback and test its numerical behaviour on the oldest supported system.

```cpp
#pragma once
#include <__charconv/chars_format.h>
#include <__charconv/from_chars_result.h>
#include <fast_float/fast_float.h>
_LIBCPP_BEGIN_NAMESPACE_STD
template<class T> requires (is_same_v<T, double> || is_same_v<T, float>)
inline from_chars_result from_chars(const char* f, const char* l, T& v,
                                    chars_format fmt = chars_format::general) {
    if (fmt == chars_format::hex) return {f, errc::invalid_argument};
    const auto mode = fmt == chars_format::fixed ? fast_float::chars_format::fixed :
                      fmt == chars_format::scientific ? fast_float::chars_format::scientific :
                      fast_float::chars_format::general;
    T temp{};
    const auto r = fast_float::from_chars(f, l, temp, mode);
    if (r.ec == errc{}) v = temp;
    return {r.ptr, r.ec};
}
_LIBCPP_END_NAMESPACE_STD
```

Set the four directory variables to the backport, fast_float and Catch2
source trees and a separate build folder. The policy settings keep CMake
from repeating a static library on Apple's link line. Disabling optional
OpenSSL discovery leaves out the real-key callbacks from the test build.

```sh
flags="-I$BACKPORT -I$FAST_FLOAT/include"
cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 -DKR_WERROR=ON \
  -DCMAKE_POLICY_DEFAULT_CMP0156=NEW -DCMAKE_POLICY_DEFAULT_CMP0179=NEW \
  -DCMAKE_DISABLE_FIND_PACKAGE_OpenSSL=ON \
  -DCMAKE_CXX_FLAGS="$flags" -DCMAKE_OBJCXX_FLAGS="$flags" \
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON -DFETCHCONTENT_SOURCE_DIR_CATCH2="$CATCH2"
cmake --build "$BUILD" --target hyperroute kr_tests
for exe in "$BUILD/hyperroute" "$BUILD/tests/kr_tests"; do
  otool -l "$exe" | grep minos
  otool -L "$exe"
done
"$BUILD/tests/kr_tests" 'golden:*' --rng-seed 96 -r compact
```

Both arm64 executables had `minos 14.0`, system libraries only and no
unresolved floating-point from_chars symbol. The backport build emitted
zero warnings and zero errors. The native comparison build had one duplicate
library linker warning. All three golden cases passed, 164 assertions.
Separate copies of the golden fixture wrote the version-normalised session
text at the hash check. Byte comparison against the native build matched
for crossing (1,748 bytes), smd-4-layer (3,008) and reverse-conflict (543).

## 321. Sixteen single edits and three controls

Used the synthetic board and replacements from
`BoardComparisonTests.test_one_change_boards` in `tests/python/test_visual_report.py`.
The split-track case belongs to item 322. For each other edit, ran
`hyperroute --board-facts` on both inputs and
`tools/visual_report.py --before before.kicad_pcb --pcb after.kicad_pcb --out out.html --json-summary out.json`.
Checked the exact net names, kinds and HTML marker against the fixture.
The two runs matched byte for byte on both builds. Each digest covers the
after-board facts, HTML and JSON in that order, separated by NUL bytes.

- Seven net changes covered track width, via position, via span, arc midpoint,
  zone fill, zone outline and pad reassignment from A to GND.
- Nine pages said **other board data differs** for zone clearance, pad size,
  pad position, copper graphic, footprint cutout, board outline, stackup,
  mask clearance and footprint position.
- The visual report missed zero edits. It gave neither signal for new UUIDs
  or for exchanging the ends of a segment or arc. UUID-only facts also matched.

The narrower board-facts summary changed on 9 of the 16 edits, including
pad reassignment. It also changed on both endpoint swaps. The 16/16 result
applies to the visual report. The separate PC timing on video remains open.

## 323. Live route pictures

The default at this revision already enables the escape planner
(`include/kr/router.hpp`). Default versus explicit `--escape-planner` gave
identical sessions on **all three** demos. The tool correctly skipped the
diff pages. Those controls took 1.715, 3.166 and 109.087 seconds in table order.

For actual changes, used `tools/route_pictures.py compare` with the native
binary and pinned commit on both sides, one installed demo per invocation.
The two small boards used default versus `--escape-planner --no-cleanup`.
ColdFire used `--no-escape-planner` versus `--escape-planner`. Each option
was passed as a separate `--base-arg=` or `--head-arg=` value. Both sides
used the same exported DSN. All six routed boards had zero new KiCad DRC
violations in each run.

| Demo | Changed nets | Different SVG pairs | Diff HTML bytes | Diff JSON bytes | Index HTML bytes | Wall seconds, runs 1 and 2 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| ecc83-pp | 3 | 3/3 | 87,141 | 4,266 | 4,802 | 2.566, 2.569 |
| pic_programmer | 18 | 6/6 | 1,087,919 | 7,867 | 4,902 | 4.865, 4.590 |
| coldfire | 152 | 6/6 | 6,135,460 | 28,446 | 4,909 | 81.466, 75.223 |

These are macOS process wall times including Python startup, with other work
running. The tool's internal elapsed times are also recorded. No PC speed or
CI timing conclusion follows. The workflow run on a route-changing PR is open.

For each pair of runs, reused the same export path with fresh intermediates.
KiCad embeds that path in the DSN. Moving it changed the provenance hash
on an earlier pass. At a fixed path both sessions, the index HTML, diff
HTML and diff JSON matched byte for byte across runs. Only timing fields
varied in the index JSON and Markdown summary. Parsed every inline SVG as XML,
compared before and after crops after removing side-specific clip IDs and
verified the diff JSON's hash of the final HTML. KiCad printed a wxApp
initialisation diagnostic during export. All comparisons exited successfully.
The 18 route-picture tests passed with live checks required and the installed
demo root added to the search list in memory. All four board comparison tests passed.

## 96. Four Phase L checks

Release CPU code used `-O3 -ffp-contract=off`. With seed 96 and the compact
reporter, `kr_tests '[item96]'` passed 25 cases and 1,203 assertions in each
build. The native filter below passed 261 cases and 210,710 assertions.

```text
[thermal_dc],[thermal_validation],[placer],[golden],[item96],[region_infer],[thermal_placement],[place_route_loop],[board-facts]
```

1. Both 45° slopes projected 1,376.923 µm to 973.632 µm. The large geometric
   multigrid fixtures in `tests/test_thermal_dc.cpp` retained 252,003 thermal
   cells and 251,001 DC cells at 250 µm. A separate native probe started
   1, 4 and 12 independent copies together behind a barrier. Every finite
   binary64 field matched the single-worker reference byte for byte. Maximum
   differences were 0 °C and 0 V. The solver has no internal thread-count
   option. This checks concurrent calls. For actual threaded work, the probe
   set `ThermalPlacementOptions.threads` to 1, 4 and 12 for superposition on
   the inductor fixture plus 16 locked, unpowered probes. All 24 predicted
   rises matched bit for bit. Hashes use the fixture's FNV fold over double bits.
2. Repeated the spatial grid fixture from `tests/test_placer.cpp` in forward
   and reversed input order. Four global iterations, 50 columns, half locked.
   All coordinates by reference and candidate counts matched. The independent
   legality check found zero overlaps and zero violations for every size.
   Density and legalizer candidate counts were 2,720 and 11,772 at 500 parts,
   4,271 and 38,841 at 1,000, and 9,381 and 152,445 at 2,000.
3. The motor trial traced 24 paths on splitflap_driver and checked four control
   inputs on motor_hbridge. Production classification thresholds remain unchanged.
4. Against a full solve, the empirical Green function reduced RMS error from
   33.798 to 4.570 °C on the synthetic cutout and from 33.489 to 3.628 °C on
   the asymmetric sink. The JSON lists mirror then empirical errors. Use a
   full solve for temperature limits.

This run covers one platform and makes no scaling claim in seconds.
